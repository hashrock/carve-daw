#pragma once

#include <cmath>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "FingerEdit.h"
#include "FingerReach.h"
#include "FirstFingerWait.h"
#include "GestureTimer.h"
#include "Haptics.h"
#include "HoldRing.h"
#include "TouchSettings.h"

namespace carve::app
{

// An editor one finger edits by the rules of FingerEdit. It says what is
// under the finger, and what a gesture means comes back as the mouse calls it
// already has, with setFingerDoes saying which of its meanings a press is to
// have.
struct FingerEditor
{
    using On = gestures::FingerEdit::On;
    using Does = gestures::FingerEdit::Does;

    struct Place
    {
        On on = On::empty;      // for a drag, which has hold of what is selected from a little way off
        juce::ValueTree under;  // for a tap or a long press: what is drawn there, if anything
    };

    virtual ~FingerEditor() = default;

    // Nothing where the press is not on the grid -- a header, a key, a lane --
    // or the tool there is one that drags for itself: such a press is left to
    // the mouse calls as it comes.
    virtual std::optional<Place> fingerIsOn (const juce::MouseEvent&) const = 0;

    // Whether the select tool is up, whose drags pick a range.
    virtual bool selectsWithDrags() const = 0;

    // A press was taken, before anything is known of it.
    virtual void fingerCameDown() {}

    // The mouse calls from here to the next of these are this gesture.
    virtual void setFingerDoes (Does) = 0;

    // Held still on something: it goes, as a step of undo, by the rules of a
    // right click.
    virtual void fingerErases (const juce::MouseEvent& press) = 0;

    // Held still on empty grid, or on something that is to get a menu: where
    // is shown, until the finger lifts or drags, or a second one makes nothing
    // of it.
    virtual void fingerHeld (const juce::MouseEvent& press) = 0;
    virtual void fingerHoldTakenBack() = 0;

    // The part of the grid that is on the screen, whose edges move the view
    // on under a finger that drags something to them; and whether that goes
    // up and down too. Empty where this gesture does no such thing.
    struct Edges
    {
        juce::Rectangle<int> onScreen;
        bool upAndDown = false;
    };

    virtual Edges edgesFor (Does) const = 0;

    // The finger so held lifted where it was: the menu of what is there.
    virtual void fingerMenu (const juce::MouseEvent& press) = 0;
};

// One finger, or a pencil, on an editor in a viewport: FingerEdit given the
// clock, the viewport to move, and the editor to do the rest.
class OneFinger : private GestureTimer
{
public:
    using Does = gestures::FingerEdit::Does;
    using Step = FirstFingerWait::Step;

    // Delivers an event to the editor, past the gestures.
    std::function<void (Step, const juce::MouseEvent&)> play;

    FingerEditor* editor = nullptr;

    bool isDown() const  { return edit.isDown(); }

    void press (const juce::MouseEvent& e, juce::Viewport* v, const FingerEditor::Place& where, bool isPencil, bool stoppedTheView)
    {
        viewport = v;
        place = where;
        pressed.emplace (e);
        pressedOnScreen = lastAt = e.getScreenPosition();
        lastMove.reset();
        keepsToView = false;
        waiting.clear();
        samples.clear();
        onlyStops = stoppedTheView;
        pressedAt = now();
        editor->fingerCameDown();
        edit.press (where.on, touchsettings::meaningOf (touchsettings::current(), editor->selectsWithDrags(), isPencil), isPencil);
        startTimer (tickMs);
    }

    void move (const juce::MouseEvent& e)
    {
        const auto before = std::exchange (lastAt, e.getScreenPosition());

        if (edit.isSpent())
            return;

        if (edit.isStill() || edit.isHeld())
        {
            if (e.getScreenPosition().getDistanceFrom (pressedOnScreen) <= FirstFingerWait::slopPixels)
                return;

            ring.hide();
            forgetTap();
            const auto does = edit.movedOff();

            // From here, not from where the finger came down: the view would
            // jump by as much as it took to tell.
            if (edit.isScrolling())
            {
                samples.push_back ({ timeOf (e), e.getScreenPosition() });
                return;
            }

            lastMove.emplace (e);
            waiting.push_back (e);
            begin (does);
            return;
        }

        if (edit.isScrolling())
        {
            if (viewport != nullptr)
                viewport->setViewPosition (viewport->getViewPosition() - (lastAt - before));

            samples.push_back ({ timeOf (e), e.getScreenPosition() });

            if (samples.size() > 32)
                samples.erase (samples.begin());
        }
        else if (edit.isEditing())
        {
            lastMove.emplace (e);
            play (Step::move, e);
        }
        else
        {
            waiting.push_back (e);
        }
    }

    void lift (const juce::MouseEvent& e)
    {
        stopTimer();
        ring.hide();

        const bool wasScrolling = edit.isScrolling(), wasEditing = edit.isEditing();
        const auto does = edit.lift();
        const bool taps = does == Does::tap && ! onlyStops;
        const bool onEmpty = taps && ! place.under.isValid();
        secondTap = taps && lastTapped == place.under && (! onEmpty || (tappedEmpty && editor->selectsWithDrags()));
        lastTapped = taps ? place.under : juce::ValueTree();
        tappedEmpty = onEmpty;

        if (wasScrolling)
        {
            letGo (e);
        }
        else if (wasEditing)
        {
            play (Step::lift, e);
            editor->setFingerDoes (Does::nothing);
        }
        else if (does == Does::menu)
        {
            editor->fingerMenu (*pressed);
        }
        else if (does != Does::nothing && ! (does == Does::tap && onlyStops))
        {
            begin (does);
            play (Step::lift, e);
            editor->setFingerDoes (Does::nothing);
        }
    }

    // A second one came down. Whether what the first began has to be taken
    // back; endEdit when it has been.
    bool secondFinger()
    {
        const bool began = edit.isEditing(), held = edit.isHeld();
        stop();

        if (held)
            editor->fingerHoldTakenBack();

        return began;
    }

    // The editor called its drag off, for Esc: the finger moves nothing now,
    // the view neither.
    void editCalledOff()  { keepsToView = true; }

    void endEdit()  { editor->setFingerDoes (Does::nothing); }

    // What was pressed is gone.
    void contentChanged()
    {
        stop();

        if (editor != nullptr)
            endEdit();
    }

    // The view gliding on after a finger let it go. True when it was.
    bool stopView()
    {
        if (velocity.isOrigin())
            return false;

        velocity = {};
        stopTimer();
        return true;
    }

    // Whether the last tap was the second on the same thing, which was there
    // before the first: only then is a double click JUCE reports one of
    // something. What the first tap put down is not opened by the next. With
    // the select tool, which puts nothing down, two on empty grid count too.
    bool wasSecondTap() const  { return secondTap; }

private:
    static constexpr int tickMs = 16;

    void forgetTap()
    {
        lastTapped = {};
        tappedEmpty = false;
    }

    void begin (Does does)
    {
        if (does == Does::nothing)
            return;

        editor->setFingerDoes (does);
        play (Step::press, *pressed);

        for (const auto& e : std::exchange (waiting, {}))
            play (Step::move, e);
    }

    void stop()
    {
        stopTimer();
        ring.hide();
        edit.cancel();
        waiting.clear();
        velocity = {};
        forgetTap();
        secondTap = false;
    }

    // How fast the finger was going over its last moments, so one that had
    // stopped before it lifted leaves the view where it is.
    void letGo (const juce::MouseEvent& e)
    {
        constexpr int momentMs = 80;
        const auto at = timeOf (e);
        std::erase_if (samples, [at] (const Sample& s) { return at - s.time > momentMs; });

        if (samples.size() < 2 || viewport == nullptr)
            return;

        const auto ms = (float) juce::jmax ((juce::int64) 10, at - samples.front().time);
        velocity = (samples.back().at - samples.front().at).toFloat() / ms;

        if (velocity.getDistanceFromOrigin() < leastSpeed * 4.0f)
        {
            velocity = {};
            return;
        }

        gliding = viewport->getViewPosition().toFloat();
        glidedAt = now();
        startTimer (tickMs);
    }

    void glide()
    {
        const auto ms = (float) (now() - glidedAt);
        glidedAt = now();
        gliding -= velocity * ms;
        velocity *= std::exp (-ms / 325.0f);   // what a list on iOS takes to come to rest

        const auto before = viewport != nullptr ? viewport->getViewPosition() : juce::Point<int>();

        if (viewport != nullptr)
            viewport->setViewPosition (gliding.roundToInt());

        // At rest, or up against the end both ways.
        if (viewport == nullptr || velocity.getDistanceFromOrigin() < leastSpeed
            || (viewport->getViewPosition() == before && gliding.roundToInt() != before))
            stopView();
    }

    void timerCallback() override
    {
        if (! velocity.isOrigin())
        {
            glide();
            return;
        }

        const auto held = (int) (now() - pressedAt);

        if (held >= FirstFingerWait::waitMs)
            begin (edit.waited());

        if (edit.isEditing())
        {
            scrollAtEdge();
            return;
        }

        if (! edit.isStill() || onlyStops)
            return;

        if (held < HoldRing::holdMs)
        {
            ring.update (pressed->eventComponent, pressed->position, held);
            return;
        }

        ring.hide();

        forgetTap();
        hapticTap();

        if (edit.heldStill (place.under.isValid()) == Does::erase)
            editor->fingerErases (*pressed);
        else
            editor->fingerHeld (*pressed);
    }

    // The finger is still, but what is under it is not: it is where it was
    // on the screen, somewhere else on the grid.
    void scrollAtEdge()
    {
        if (keepsToView || viewport == nullptr || ! lastMove || lastMove->eventComponent == nullptr)
            return;

        const auto edges = editor->edgesFor (edit.whatItDoes());
        const auto area = edges.onScreen;
        const juce::Point<int> by { fingerreach::edgeStep (lastAt.x, pressedOnScreen.x, area.getX(), area.getRight()),
                                    edges.upAndDown ? fingerreach::edgeStep (lastAt.y, pressedOnScreen.y, area.getY(), area.getBottom()) : 0 };

        if (by.isOrigin())
            return;

        const auto before = viewport->getViewPosition();
        viewport->setViewPosition (before + by);

        if (viewport->getViewPosition() != before)
            play (Step::move, lastMove->withNewPosition (lastMove->eventComponent->getLocalPoint (nullptr, lastAt.toFloat())));
    }

    static constexpr float leastSpeed = 0.03f;   // pixels a millisecond

    struct Sample
    {
        juce::int64 time = 0;
        juce::Point<int> at;
    };

    gestures::FingerEdit edit;
    FingerEditor::Place place;
    juce::Component::SafePointer<juce::Viewport> viewport;
    std::optional<juce::MouseEvent> pressed;
    juce::Point<int> lastAt, pressedOnScreen;
    std::optional<juce::MouseEvent> lastMove;
    std::vector<juce::MouseEvent> waiting;
    juce::uint32 pressedAt = 0, glidedAt = 0;
    HoldRing ring;
    bool onlyStops = false, secondTap = false, tappedEmpty = false, keepsToView = false;
    juce::ValueTree lastTapped;
    std::vector<Sample> samples;
    juce::Point<float> velocity, gliding;
};

} // namespace carve::app
