#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "FingerTaps.h"
#include "FirstFingerWait.h"
#include "LongPress.h"
#include "OneFinger.h"
#include "MenuRise.h"
#include "PhoneScreen.h"
#include "WindowHost.h"
#include "TouchMetrics.h"

namespace carve::app
{

// The part of the display a window may use: inside the status bar, the home
// indicator and the rounded corners.
inline juce::Rectangle<int> usableScreenArea()
{
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        return display->safeAreaInsets.subtractedFrom (display->userBounds.toNearestInt()).reduced (isTouchUi ? 4 : 0);

    return {};
}

// The fingers on an editor inside a viewport -- the piano roll, the playlist.
//
// One finger on the grid edits, or moves the view, by the rules of FingerEdit
// (see OneFinger); two scroll and zoom. The viewport itself is told not to
// scroll under a dragging finger (see leaveDragsToContent), and the editor
// passes its mouse events through one of these first. A press that is not on
// the grid, or is a tool's that drags for itself, is kept back for a moment
// (see FirstFingerWait), so the first finger of two begins nothing; when the
// second is later than that, the gesture the first one began is called off.
// One that would draw waits until it is no long press either (see
// startsDrawing). From there the two fingers
// move the viewport until both are lifted: the point between them drags the
// view, and -- if the editor gave an onPinch -- spreading or closing them
// zooms it, each axis on its own, about that same point.
//
// A pencil is one finger that draws where it is dragged. A mouse, which an
// iPad may have as well, is let through as it is on the desktop. Whichever of
// them is down first is the only one there is until it lifts.
//
// Each of mouseDown / mouseDrag / mouseUp returns true when the event was
// part of a scroll, or is kept back, and the editor should do nothing with
// it. One kept back comes to the editor's own mouseDown / mouseDrag / mouseUp
// again when its time comes, and is let through.
class TwoFingerScroll
{
public:
    // How far the fingers have spread (above 1) or closed since the last
    // call, along each axis, and the point between them in screen
    // coordinates, which the zoom should hold still. An axis the fingers lie
    // across too little to measure, or have not yet pinched along, is 1.
    struct Pinch
    {
        double scaleX = 1.0, scaleY = 1.0;
        juce::Point<int> centre;
    };

    std::function<void (const Pinch&)> onPinch;

    // Two fingers tapped the editor, or three, as in the flipbook (see
    // FingerTaps): undo and redo. The view is back where it was before the
    // tap moved it, and nothing the fingers did is left.
    std::function<void (int fingers)> onTap;

    // Whether a press here puts something new in the song. It is kept back
    // until it lifts or moves off, a pencil's and a mouse's too: held still
    // it becomes a long press (LongPressAsRightClick), which draws nothing.
    std::function<bool (const juce::MouseEvent&)> startsDrawing;

    // Which finger an event is, or that it is no finger; nothing where there
    // are none to tell apart. A test, on a desktop with no touch screen,
    // answers for its own.
    enum class Kind { finger, pencil, mouse };

    struct Finger
    {
        int index = 0;
        Kind kind = Kind::finger;
    };

    std::function<std::optional<Finger> (const juce::MouseEvent&)> identify = [] (const juce::MouseEvent& e) -> std::optional<Finger>
    {
        if (! isTouchUi)
            return std::nullopt;

        return Finger { e.source.getIndex(), e.source.isTouch() ? Kind::finger
                                             : e.source.getType() == juce::MouseInputSource::InputSourceType::pen ? Kind::pencil
                                                                                                                 : Kind::mouse };
    };

    // The editor whose grid one finger edits. Without one, one finger is the
    // mouse everywhere.
    void setEditor (FingerEditor& editor)  { oneFinger.editor = &editor; }

    // The next drag picks a range, wherever it starts.
    void pickRangeNext()  { oneFinger.pickRangeNext(); }

    // The editor's own drag was called off with the finger still down.
    void editCalledOff()  { oneFinger.editCalledOff(); }

    // The view, gliding on from a finger that let it go, stays where it is.
    void stopView()  { oneFinger.stopView(); }

    // For the editor's mouseDoubleClick, which JUCE calls for any two presses
    // close together: whether they were two taps on one thing.
    bool isDoubleTap() const  { return ! tookPress || oneFinger.wasSecondTap(); }

    TwoFingerScroll()
    {
        firstFinger.play = oneFinger.play = [this] (FirstFingerWait::Step step, const juce::MouseEvent& e)
        {
            const juce::ScopedValueSetter<bool> svs (playingBack, true);

            switch (step)
            {
                case FirstFingerWait::Step::press: e.eventComponent->mouseDown (e); break;
                case FirstFingerWait::Step::move:  e.eventComponent->mouseDrag (e); break;
                case FirstFingerWait::Step::lift:  e.eventComponent->mouseUp (e); break;
            }
        };
    }

    // cancelGesture undoes whatever the first finger's press started.
    bool mouseDown (const juce::MouseEvent& e, juce::Viewport* viewport,
                    const std::function<void()>& cancelGesture)
    {
        const auto known = playingBack ? std::nullopt : identify (e);

        if (! known)
            return false;

        const auto finger = known->index;

        if (isAnothersTurn (*known))
            return true;

        // A third may be tapping with the other two, and is nobody's
        // otherwise.
        if (finger > 1)
        {
            if (scrolling)
                tapDown (finger, e);

            return true;
        }

        current[finger] = e.getScreenPosition();

        const bool stoppedTheView = oneFinger.stopView();

        if (finger == 0)
        {
            down[0] = true;
            downKind = known->kind;
            tookPress = false;

            if (oneFinger.editor != nullptr)
                letLongPressesBe (*e.eventComponent, known->kind == Kind::mouse);

            // As on the desktop, a held button and all.
            if (known->kind == Kind::mouse)
            {
                scrolling = swallowing = false;
                return false;
            }

            if (e.mods.isPopupMenu() && pressIsOld)
                return true;

            pressIsOld = false;

            // Lifted and put back while the other stayed: the same scroll
            // goes on.
            if (swallowing && down[1])
            {
                taps.callOff();
                startScroll (viewport);
                return true;
            }

            scrolling = swallowing = false;
            taps = {};   // a third finger of the last ones may be down yet
            tapDown (finger, e);

            // Not a right click, which is a long press that has waited
            // already.
            if (e.mods.isPopupMenu())
                return false;

            if (oneFinger.editor != nullptr)
            {
                if (const auto place = oneFinger.editor->fingerIsOn (e))
                {
                    tookPress = true;
                    letLongPressesBe (*e.eventComponent, true);
                    pressedOn = e.eventComponent;
                    oneFinger.press (e, viewport, *place, known->kind == Kind::pencil, stoppedTheView);
                    return true;
                }
            }

            const bool draws = startsDrawing && startsDrawing (e);

            if (known->kind == Kind::pencil && ! draws)
                return false;

            firstFinger.hold (e, draws);
            return true;
        }

        // The first finger is on something else -- a toolbar, the volume's
        // fader -- or has had its long press: this one is not the second of
        // two here. Taking back "the first one's gesture" would take back
        // the last edit.
        if (! down[0])
            return true;

        if (swallowing)
            taps.callOff();   // put back, too

        tapDown (finger, e);
        viewBeforeTap = viewport != nullptr ? viewport->getViewPosition() : juce::Point<int>();

        // Nothing has begun: there is nothing to call off.
        const bool edited = oneFinger.isDown();
        const bool began = edited ? oneFinger.secondFinger() : ! tookPress && ! firstFinger.isHolding();
        firstFinger.drop();

        // Before the second finger is counted as down: calling the gesture
        // off may come back through mouseUp with this same event.
        if (began && ! swallowing && cancelGesture)
            cancelGesture();

        if (edited)
        {
            oneFinger.endEdit();
            endPress();
        }

        down[1] = true;
        startScroll (viewport);
        return true;
    }

    bool mouseDrag (const juce::MouseEvent& e, juce::Viewport* viewport)
    {
        const auto known = playingBack ? std::nullopt : identify (e);

        if (! known)
            return false;

        const auto finger = known->index;

        if (isAnothersTurn (*known) || isStray (finger))
            return true;

        // In screen coordinates: the editor itself moves as it scrolls.
        taps.fingerMoved (finger, (float) e.getScreenX(), (float) e.getScreenY());

        if (finger > 1)
            return true;

        current[finger] = e.getScreenPosition();

        if (oneFinger.isDown())
        {
            oneFinger.move (e);
            return true;
        }

        if (firstFinger.isHolding())
        {
            firstFinger.add (FirstFingerWait::Step::move, e);
            return true;
        }

        if (! swallowing)
            return false;

        if (scrolling && viewport != nullptr)
        {
            const auto nowCentre = centre();
            const auto nowSpan = span();

            // A two-finger scroll is never perfectly rigid, so a zoom waits
            // until the fingers have clearly spread or closed along its axis.
            pinchingX = pinchingX || pinchedAlong (startSpan.x, nowSpan.x);
            pinchingY = pinchingY || pinchedAlong (startSpan.y, nowSpan.y);

            if (onPinch && (pinchingX || pinchingY))
            {
                Pinch pinch;
                pinch.centre = nowCentre;
                pinch.scaleX = pinchingX ? ratio (lastSpan.x, nowSpan.x) : 1.0;
                pinch.scaleY = pinchingY ? ratio (lastSpan.y, nowSpan.y) : 1.0;

                if (pinch.scaleX != 1.0 || pinch.scaleY != 1.0)
                    onPinch (pinch);
            }

            // Then the view follows the point between the fingers.
            viewport->setViewPosition (viewport->getViewPosition() - (nowCentre - lastCentre));

            lastCentre = nowCentre;
            lastSpan = nowSpan;
        }

        return true;
    }

    bool mouseUp (const juce::MouseEvent& e, juce::Viewport* viewport)
    {
        const auto known = playingBack ? std::nullopt : identify (e);

        if (! known)
            return false;

        const auto finger = known->index;

        if (isAnothersTurn (*known) || isStray (finger))
            return true;

        const auto tapped = taps.fingerUp (finger, GestureTimer::timeOf (e));

        if (finger > 1)
        {
            finishTap (tapped, viewport);
            return true;
        }

        down[finger] = false;

        if (oneFinger.isDown())
        {
            endPress();
            oneFinger.lift (e);
            return true;
        }

        // A tap, over before the wait is.
        if (firstFinger.isHolding())
        {
            firstFinger.add (FirstFingerWait::Step::lift, e);
            firstFinger.release();
            return true;
        }

        if (! swallowing)
            return false;

        // One finger left is not a scroll, and not a new gesture either:
        // nothing more happens until both are up.
        scrolling = false;
        swallowing = down[0] || down[1];
        finishTap (tapped, viewport);
        return true;
    }

    // The press being kept back was a long one: the right click is all it is.
    void pressWasLong()  { firstFinger.drop(); }

    // What the editor shows is another song or pattern now. A finger still on
    // it pressed the one before: what is kept back of it is dropped, and so
    // is its long press, whose right click would clear what is there now.
    void contentChanged()
    {
        firstFinger.drop();
        oneFinger.contentChanged();
        endPress();
        taps.callOff();
        pressIsOld = true;
    }

private:
    // One that was no second finger as it came down is none as it moves and
    // lifts, though the first may have come here since. Nor is one that came
    // down while something else was on the glass, once that has lifted.
    bool isStray (int finger) const  { return finger <= 1 && ! down[finger]; }

    // A finger, a pencil and a mouse all count from the same number, so one
    // of another kind than what is down is told by that: a hand resting on
    // the screen while its pencil draws.
    bool isAnothersTurn (const Finger& finger) const  { return down[0] && finger.kind != downKind; }

    void endPress()
    {
        if (pressedOn != nullptr)
            letLongPressesBe (*pressedOn, false);

        pressedOn = nullptr;
    }

    // Whether the app's own long press (LongPressAsRightClick) is to keep off
    // this press: it asks once the press has been here.
    static void letLongPressesBe (juce::Component& component, bool shouldBe)
    {
        if (shouldBe)
            optOutOfLongPress (component);
        else
            component.getProperties().remove (noLongPressProperty);
    }

    void tapDown (int finger, const juce::MouseEvent& e)
    {
        taps.fingerDown (finger, GestureTimer::timeOf (e), (float) e.getScreenX(), (float) e.getScreenY());
    }

    // The last thing done with an event: what it undoes may be anything.
    void finishTap (int fingers, juce::Viewport* viewport)
    {
        if ((fingers != 2 && fingers != 3) || ! onTap)
            return;

        // Fingers are never quite still. The zoom needs no putting back: they
        // have moved less than it takes to begin one.
        if (viewport != nullptr)
            viewport->setViewPosition (viewBeforeTap);

        onTap (fingers);
    }

    // Fingers closer than this along an axis are not measuring it.
    static constexpr int minimumSpan = 40;
    static constexpr int pinchThreshold = 24;

    // Measured from where both fingers are now, not from where the first one
    // landed.
    void startScroll (const juce::Viewport* viewport)
    {
        swallowing = true;
        scrolling = viewport != nullptr;
        lastCentre = centre();
        startSpan = lastSpan = span();
        pinchingX = pinchingY = false;
    }

    juce::Point<int> centre() const  { return (current[0] + current[1]) / 2; }

    juce::Point<int> span() const
    {
        const auto d = current[1] - current[0];
        return { std::abs (d.x), std::abs (d.y) };
    }

    static bool pinchedAlong (int from, int to)
    {
        return juce::jmax (from, to) >= minimumSpan && std::abs (to - from) > pinchThreshold;
    }

    static double ratio (int before, int now)
    {
        if (before < minimumSpan / 2 || now < minimumSpan / 2)
            return 1.0;

        return juce::jlimit (0.8, 1.25, (double) now / (double) before);
    }

    bool down[2] = { false, false };
    juce::Point<int> current[2], lastCentre, startSpan, lastSpan;
    bool swallowing = false, scrolling = false;
    bool pinchingX = false, pinchingY = false;

    gestures::FingerTaps taps;
    juce::Point<int> viewBeforeTap;

    FirstFingerWait firstFinger;
    OneFinger oneFinger;
    juce::Component::SafePointer<juce::Component> pressedOn;   // while one finger's press on the grid lasts
    Kind downKind = Kind::finger;
    bool tookPress = false;     // the last press was one finger's on the grid
    bool playingBack = false;
    bool pressIsOld = false;
};

// The same mouse event with some modifier keys held as well. A touch screen
// has no keys to hold, so the editors that read Alt (erase) or Shift (add to
// the selection) from every press give it toolbar toggles that latch the key
// instead, and pass each event through this before reading it.
inline juce::MouseEvent withModifiers (const juce::MouseEvent& e, juce::ModifierKeys extra)
{
    if (extra.getRawFlags() == 0)
        return e;

    return juce::MouseEvent (e.source, e.position, e.mods.withFlags (extra.getRawFlags()),
                             e.pressure, e.orientation, e.rotation, e.tiltX, e.tiltY,
                             e.eventComponent, e.originalComponent, e.eventTime,
                             e.mouseDownPosition, e.mouseDownTime, e.getNumberOfClicks(),
                             e.mouseWasDraggedSinceMouseDown());
}

// For a viewport whose content takes drags itself. JUCE scrolls a viewport
// under a dragging finger unless told not to, which turns every note moved
// into a scroll as well.
inline void leaveDragsToContent (juce::Viewport& viewport)
{
    if (isTouchUi)
        viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
}

// A viewport whose content is all controls -- knobs, pads, envelopes -- and
// has no two-finger scroll of its own: the scroll bars do it, which on a
// touch screen are already wide enough for a finger.
inline void scrollByBarsOnly (juce::Viewport& viewport)
{
    if (! isTouchUi)
        return;

    leaveDragsToContent (viewport);
}

// The same, but where the content is taller than a phone's screen and has
// room between its controls: a drag that starts there scrolls. One on a
// control is the control's. Call it again when the content has changed.
inline void letBackgroundScroll (juce::Viewport& viewport)
{
    if (! isTouchUi || viewport.getViewedComponent() == nullptr)
        return;

    // A control is whatever takes the mouse and has nothing in it, or one of
    // JUCE's that is built out of others; the rest are the panels they are on.
    const auto keep = [] (auto&& self, juce::Component& parent) -> void
    {
        for (auto* child : parent.getChildren())
        {
            const bool isText = dynamic_cast<juce::Label*> (child) != nullptr;

            if (dynamic_cast<juce::Slider*> (child) != nullptr || dynamic_cast<juce::ListBox*> (child) != nullptr
                || dynamic_cast<juce::TextEditor*> (child) != nullptr || dynamic_cast<juce::ComboBox*> (child) != nullptr
                || (child->getNumChildComponents() == 0 && ! isText))
                child->setViewportIgnoreDragFlag (true);
            else
                self (self, *child);
        }
    };

    keep (keep, *viewport.getViewedComponent());
    viewport.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::nonHover);
}

struct BarScrolledViewport : juce::Viewport
{
    BarScrolledViewport() { scrollByBarsOnly (*this); }
};

// The title bar of every window but the main one. On the desktop it is the
// system's. iOS has no system title bar to ask for -- a second window would
// come up as a bare rectangle with nothing to close it by or move it with --
// so there the window draws its own, tall enough for a finger, and stays
// above the main window, which fills the screen and would otherwise swallow
// it at the first tap. It is also made to fit the screen, since nothing there
// can be dragged back from beyond the edge. Where the windows are in tabs it
// goes under one of the main window's instead (WindowTabs).
//
// Call it where setUsingNativeTitleBar (true) would have gone.
inline void useSystemTitleBar (juce::DocumentWindow& window)
{
    if (! isTouchUi)
    {
        window.setUsingNativeTitleBar (true);
        return;
    }

    window.setUsingNativeTitleBar (false);
    window.setTitleBarHeight (touchTarget::minimum);   // a close button a finger can hit
    window.setTitleBarButtonsRequired (juce::DocumentWindow::closeButton, true);
    window.setAlwaysOnTop (true);

    if (auto* host = windowHost())
    {
        host->adopt (window);
        return;
    }

    // After the constructor that called this has finished sizing and placing
    // the window, whatever order it does that in.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<juce::DocumentWindow> (&window)]
    {
        if (safe == nullptr)
            return;

        if (const auto area = usableScreenArea(); ! area.isEmpty())
            safe->setBounds (safe->getBounds().constrainedWithin (area));
    });
}

// After the screen turns, every window from useSystemTitleBar brought back
// inside it. iOS moves such a window so its centre keeps its place but keeps
// its size, so one laid out for the screen held sideways can hang off the
// edge of the screen held upright, with nothing to drag it back by. The main
// window, which is the whole screen, follows the turn by itself.
inline void keepWindowsOnScreen()
{
    if (! isTouchUi || windowHost() != nullptr)
        return;

    // After iOS has moved them, whichever of us hears of the turn first.
    juce::MessageManager::callAsync ([]
    {
        const auto area = usableScreenArea();

        if (area.isEmpty() || windowHost() != nullptr)
            return;

        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* window = dynamic_cast<juce::DocumentWindow*> (juce::TopLevelWindow::getTopLevelWindow (i)))
                if (window->isOnDesktop() && window->isAlwaysOnTop() && ! window->isFullScreen())
                    window->setBounds (window->getBounds().constrainedWithin (area));
    });
}

// A menu's submenus laid out in place, each under a header carrying its
// name. Item IDs are kept, so the callback that handles the result needs no
// change.
inline juce::PopupMenu flattenSubmenus (const juce::PopupMenu& menu)
{
    juce::PopupMenu flat;
    bool separatorDue = false; // added before the next item, so none trails

    auto add = [&] (const juce::PopupMenu::Item& item)
    {
        if (separatorDue && flat.getNumItems() > 0)
            flat.addSeparator();

        separatorDue = false;
        flat.addItem (item);
    };

    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        const auto& item = it.getItem();

        if (item.isSeparator)
        {
            separatorDue = true;
            continue;
        }

        if (item.subMenu == nullptr)
        {
            add (item);
            continue;
        }

        const auto inner = flattenSubmenus (*item.subMenu);

        // An empty or disabled submenu stays a single dim line, as the
        // desktop shows it.
        if (! item.isEnabled || inner.getNumItems() == 0)
        {
            juce::PopupMenu::Item dim (item.text);
            dim.isEnabled = false;
            add (dim);
            continue;
        }

        separatorDue = true;
        juce::PopupMenu::Item header (item.text);
        header.isSectionHeader = true;
        add (header);

        for (juce::PopupMenu::MenuItemIterator sub (inner); sub.next();)
        {
            if (sub.getItem().isSeparator)
                separatorDue = true;
            else
                add (sub.getItem());
        }

        separatorDue = true;
    }

    return flat;
}

namespace detail
{
    // The top line of a submenu being walked: the submenu's name, as a
    // header, behind a chevron pointing back. Tapping anywhere on it goes
    // back a level. The chevron sits in the column the items' ticks use, so
    // the name lines up with the items under it.
    struct MenuBackHeader : juce::PopupMenu::CustomComponent
    {
        explicit MenuBackHeader (juce::String titleToShow) : title (std::move (titleToShow)) {}

        void getIdealSize (int& idealWidth, int& idealHeight) override
        {
            idealWidth = textLeft + juce::GlyphArrangement::getStringWidthInt (font(), title) + 24;
            idealHeight = touchTarget::minimum;
        }

        void paint (juce::Graphics& g) override
        {
            auto& lf = getLookAndFeel();
            auto r = getLocalBounds().toFloat();

            g.setColour (isItemHighlighted() ? lf.findColour (juce::PopupMenu::highlightedBackgroundColourId)
                                             : lf.findColour (juce::PopupMenu::backgroundColourId).darker (0.35f));
            g.fillRect (r.reduced (1.0f, 0.0f));

            g.setColour (lf.findColour (juce::PopupMenu::textColourId).withAlpha (0.25f));
            g.fillRect (r.removeFromBottom (1.0f).reduced (1.0f, 0.0f));

            g.setColour (isItemHighlighted() ? lf.findColour (juce::PopupMenu::highlightedTextColourId)
                                             : lf.findColour (juce::PopupMenu::headerTextColourId));
            drawMenuChevron (g, juce::Rectangle<float> (chevronLeft, 0.0f, chevronWidth, r.getHeight())
                                    .withSizeKeepingCentre (chevronWidth, chevronHeight), false);

            g.setFont (font());
            g.drawFittedText (title, getLocalBounds().withTrimmedLeft (textLeft).withTrimmedRight (12),
                              juce::Justification::centredLeft, 1);
        }

    private:
        juce::Font font() { return getLookAndFeel().getPopupMenuFont().boldened(); }

        static constexpr float chevronLeft = 8.0f, chevronWidth = 18.0f, chevronHeight = 16.0f;
        static constexpr int textLeft = 35;   // where the items' text starts, past the tick column

        juce::String title;
    };

    // IDs of the lines a walked menu adds (every submenu line shares one), well above any the app gives its
    // own items.
    inline constexpr int menuBackId = menurise::firstStepResult;
    inline constexpr int menuDimId = menuBackId + 1;
    inline constexpr int menuFirstSubmenuId = menuBackId + 0x100;

    struct MenuLevel
    {
        juce::PopupMenu menu;
        juce::String title;
    };

    inline void showMenuLevel (std::shared_ptr<std::vector<MenuLevel>> trail,
                               juce::PopupMenu::Options options,
                               std::function<void (int)> callback,
                               int slideFrom = 0);

    // Brings a menu level in the way a navigation stack does: from the right
    // going in, from the left going back, fading up as it comes. The whole
    // window moves at its own size, so its lines are never laid out again on
    // the way, as they would be if the menu grew or shrank.
    inline void slideMenuIn (juce::Component& window, int from)
    {
        constexpr int distance = 24, milliseconds = 160;

        const auto finalBounds = window.getBounds();
        window.setBounds (finalBounds.translated (from * distance, 0));
        window.setAlpha (0.0f);
        juce::Desktop::getInstance().getAnimator().animateComponent (&window, finalBounds, 1.0f, milliseconds,
                                                                     false, 2.0, 0.0);   // fast start, eased stop
    }

    // Moves a walked menu to another level from inside the tap that asked
    // for it. JUCE asks this while the tapped menu is still on screen, so the
    // next level is up before the old one goes; showing it from the old
    // menu's result instead left a frame with no menu at all, and every step
    // in and out flickered.
    struct MenuStep final : juce::PopupMenu::CustomCallback
    {
        MenuStep (std::shared_ptr<std::vector<MenuLevel>> t, std::optional<MenuLevel> l,
                  juce::PopupMenu::Options o, std::function<void (int)> c)
            : trail (std::move (t)), into (std::move (l)), options (std::move (o)), callback (std::move (c)) {}

        bool menuItemTriggered() override
        {
            if (into.has_value())
                trail->push_back (*into);
            else
                trail->pop_back();

            showMenuLevel (trail, options, callback, into.has_value() ? 1 : -1);
            return true;   // the old menu's result: its callback knows to ignore it
        }

        std::shared_ptr<std::vector<MenuLevel>> trail;
        std::optional<MenuLevel> into;   // empty to go back
        juce::PopupMenu::Options options;
        std::function<void (int)> callback;
    };

    // The last menu in the trail, its submenus turned into lines that show
    // them in its place.
    inline void showMenuLevel (std::shared_ptr<std::vector<MenuLevel>> trail,
                               juce::PopupMenu::Options options,
                               std::function<void (int)> callback,
                               int slideFrom)
    {
        const auto level = trail->back();
        juce::PopupMenu shown;

        if (trail->size() > 1)
        {
            juce::PopupMenu::Item back (TRANS ("Back") + ": " + level.title);   // what a screen reader says
            back.itemID = menuBackId;
            back.customComponent = new MenuBackHeader (level.title);
            back.customCallback = new MenuStep (trail, std::nullopt, options, callback);
            shown.addItem (std::move (back));
        }

        for (juce::PopupMenu::MenuItemIterator it (level.menu); it.next();)
        {
            auto item = it.getItem();

            if (item.subMenu != nullptr)
            {
                if (! item.isEnabled || item.subMenu->getNumItems() == 0)
                {
                    item.itemID = menuDimId;
                    item.isEnabled = false;
                }
                else
                {
                    item.itemID = menuFirstSubmenuId;
                    item.customCallback = new MenuStep (trail, MenuLevel { *item.subMenu, item.text }, options, callback);
                    item.shortcutKeyDescription = submenuMarker();
                }

                item.subMenu.reset();
            }

            shown.addItem (std::move (item));
        }

        const juce::ScopedValueSetter<bool> fromTheSide (menurise::comesFromTheSide(), slideFrom != 0);
        shown.showMenuAsync (options, [callback] (int result)
        {
            // Back and the submenu lines have already shown the next level.
            if (result != menuBackId && result != menuFirstSubmenuId && callback)
                callback (result);
        });

        // JUCE makes the menu's window the modal component before returning.
        if (auto* window = juce::Component::getCurrentlyModalComponent(); slideFrom != 0 && window != nullptr)
            slideMenuIn (*window, slideFrom);
    }
} // namespace detail

// A menu with submenus, shown as this platform can use it.
//
// JUCE opens a submenu once the pointer has rested on its item for a moment,
// and a finger tap is over before that: on the iPad a tap on "Open Recent >"
// does nothing, and only pressing and holding opens it. So on a touch screen
// a short menu has its submenus laid out in place (flattenSubmenus), every
// item one tap away. A long one -- "+ Generator", with every instrument --
// would not fit the screen that way, so it is walked instead: tapping a
// submenu's line shows that submenu in the menu's place, under a header
// with its name that goes back when tapped. Either way the callback gets the chosen item's own ID,
// or 0 when nothing was chosen. On the desktop the menu is shown as it is.
inline void showMenuForThisPlatform (const juce::PopupMenu& menu,
                                     const juce::PopupMenu::Options& options,
                                     std::function<void (int)> callback)
{
    if (! isTouchUi)
    {
        juce::PopupMenu (menu).showMenuAsync (options, std::move (callback));
        return;
    }

    constexpr int mostLinesLaidFlat = 16;   // about what an upright iPad mini shows at a finger's line height

    if (auto flat = flattenSubmenus (menu); flat.getNumItems() <= mostLinesLaidFlat)
    {
        flat.showMenuAsync (menuOptions (options), std::move (callback));
        return;
    }

    auto trail = std::make_shared<std::vector<detail::MenuLevel>>();
    trail->push_back ({ menu, {} });
    detail::showMenuLevel (trail, menuOptions (options), std::move (callback));
}

} // namespace carve::app
