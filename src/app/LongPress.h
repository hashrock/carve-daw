#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "FirstFingerWait.h"
#include "GestureTimer.h"
#include "Haptics.h"
#include "HoldRing.h"

namespace carve::app
{

// A component where a finger held still means something of its own, so a long
// press there must not turn into a right click: a knob or a fader being held
// at a value (the press would end the drag and open nothing), a pad being
// played, an editor that times its own long press. Everything inside it is
// left alone too.
inline constexpr const char* noLongPressProperty = "carveNoLongPress";

inline void optOutOfLongPress (juce::Component& component)
{
    component.getProperties().set (noLongPressProperty, true);
}

inline bool wantsLongPress (const juce::Component* component)
{
    for (auto* c = component; c != nullptr; c = c->getParentComponent())
    {
        // Every slider -- a synth's knob, a mixer's fader, a send -- is held
        // still as often as it is moved, and has no right click to reach.
        if (c->getProperties()[noLongPressProperty] || dynamic_cast<const juce::Slider*> (c) != nullptr)
            return false;
    }

    return true;
}

// A component that keeps a press back while it may still be a long one, to be
// told that it is: the press comes to nothing, and the right click follows.
struct KeepsPressesBack
{
    virtual ~KeepsPressesBack() = default;
    virtual void pressWasLong() = 0;
};

// A long press, delivered as a right click.
//
// The app was written for a mouse, and its second button does a great deal:
// every context menu, and deleting -- a right click on a note, a clip or the
// selection takes it away. A touch screen has no second button, so without
// this none of that can be reached at all. Holding a finger still is the
// gesture iOS users already know for "the other thing this does", so it is
// sent to the component under the finger as a right click, exactly as a mouse
// would send it; nothing that handles one has to know the difference.
//
// It listens to every mouse event in the app (add it to the Desktop as a
// global listener) and does nothing until a press has stayed put for the
// hold time.
class LongPressAsRightClick : public juce::MouseListener,
                              private GestureTimer
{
public:
    LongPressAsRightClick() = default;

    // Whether a finger other than the first is on the screen. A test, on a
    // desktop with no touch screen, answers for its own.
    std::function<bool()> anotherFingerIsDown = []
    {
        const auto& desktop = juce::Desktop::getInstance();

        for (int i = 0; i < desktop.getNumMouseSources(); ++i)
            if (const auto* finger = desktop.getMouseSource (i); finger->isTouch() && finger->getIndex() != 0 && finger->isDragging())
                return true;

        return false;
    };

    void mouseDown (const juce::MouseEvent& e) override
    {
        stopTimer();

        // Its own right click arrives back here, as would a second finger:
        // neither is the start of a press to time.
        if (sending || e.mods.isPopupMenu())
            return;

        // A second finger calls off the first one's press: two fingers
        // are a scroll or a pinch, never a long press.
        if (e.source.getIndex() != 0)
        {
            cancel();
            return;
        }

        cancel();

        // The press took away what it was on (a popup put away by a touch
        // outside it). JUCE names the nearest parent left in its place, and
        // tells nobody of that finger's moves or of its lifting: a press
        // timed here would never end. It has done what it was for.
        if (e.source.getComponentUnderMouse() == nullptr)
            return;

        if (! wantsLongPress (e.eventComponent))
            return;

        // Two fingers scrolling, and the first put back: held still, it is
        // still a scroll.
        if (anotherFingerIsDown())
            return;

        target = e.eventComponent;
        position = e.position;
        source = e.source.getIndex();
        pressedAt = now();
        startTimer (tickMs);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        // A finger is never perfectly still; past this it is a drag.
        if (isTimerRunning() && e.source.getIndex() == source
            && (e.getDistanceFromDragStart() > slopPixels || ! wantsLongPress (e.eventComponent)))
            cancel();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.source.getIndex() == source)
            cancel();
    }

private:
    static constexpr int holdMs = HoldRing::holdMs;
    static constexpr int slopPixels = FirstFingerWait::slopPixels;
    static constexpr int tickMs = 16;

    void cancel()
    {
        stopTimer();
        ring.hide();
    }

    void timerCallback() override
    {
        // Or the press has turned out to be a hold of something.
        if (target == nullptr || ! target->isShowing() || ! wantsLongPress (target))
        {
            cancel();
            return;
        }

        const auto held = (int) (now() - pressedAt);

        if (held < holdMs)
        {
            ring.update (target.getComponent(), position, held);
            return;
        }

        cancel();
        hapticTap();

        auto mouse = juce::Desktop::getInstance().getMouseSource (source);

        if (mouse == nullptr)
            return;

        const juce::ScopedValueSetter<bool> scope (sending, true);
        const auto sentAt = juce::Time::getCurrentTime();

        auto event = [&] (juce::ModifierKeys mods)
        {
            return juce::MouseEvent (*mouse, position, mods, juce::MouseInputSource::defaultPressure,
                                     juce::MouseInputSource::defaultOrientation,
                                     juce::MouseInputSource::defaultRotation,
                                     juce::MouseInputSource::defaultTiltX, juce::MouseInputSource::defaultTiltY,
                                     target.getComponent(), target.getComponent(), sentAt, position, sentAt, 1, false);
        };

        const auto keys = juce::ModifierKeys::currentModifiers.withoutMouseButtons();

        // The press that has been held is a left button down as far as the
        // component knows, with whatever that started -- a move, a rubber
        // band -- still under way. That is ended first, so the right click
        // arrives at a component that is at rest, as it would from a mouse.
        // Each call may have deleted the component, hence the checks.
        if (auto* keeper = dynamic_cast<KeepsPressesBack*> (target.getComponent()))
            keeper->pressWasLong();

        target->mouseUp (event (keys.withFlags (juce::ModifierKeys::leftButtonModifier)));

        if (target != nullptr)
            target->mouseDown (event (keys.withFlags (juce::ModifierKeys::rightButtonModifier)));

        if (target != nullptr)
            target->mouseUp (event (keys.withFlags (juce::ModifierKeys::rightButtonModifier)));
    }

    juce::Component::SafePointer<juce::Component> target;
    juce::Point<float> position;
    int source = 0;
    bool sending = false;
    juce::uint32 pressedAt = 0;
    HoldRing ring;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LongPressAsRightClick)
};

} // namespace carve::app
