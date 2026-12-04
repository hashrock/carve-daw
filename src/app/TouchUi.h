#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// What differs on a screen that is touched rather than pointed at. Today that
// is the iPad build, which is a prototype: one full-screen window, no window
// manager, no menu bar, and no right mouse button.
//
// CARVE_FORCE_TOUCH_UI (cmake -DCARVE_FORCE_TOUCH_UI=ON) builds the desktop
// app with the touch layout, for looking at it -- and clicking through it,
// a long mouse press standing in for a held finger -- without a simulator.
// Release builds never set it.
#if JUCE_IOS || CARVE_FORCE_TOUCH_UI
inline constexpr bool isTouchUi = true;
#else
inline constexpr bool isTouchUi = false;
#endif

// How thick a scroll bar is on a touch screen: something a finger can hold.
// JUCE's 8px is a mouse's target, and on the iPad it is a line to aim at. It
// is the default for every viewport and list (see CarveLookAndFeel), and the
// few that set their own thickness ask scrollBarThickness() for it.
inline constexpr int touchScrollBarThickness = 20;

// A scroll bar's thickness: what the desktop build asks for, or the touch
// one's.
constexpr int scrollBarThickness (int onDesktop)
{
    return isTouchUi ? touchScrollBarThickness : onDesktop;
}

// A size, as this platform wants it: the desktop's, or the touch build's.
constexpr int forTouch (int onDesktop, int onTouch)
{
    return isTouchUi ? onTouch : onDesktop;
}

// What a finger can hit, in one place, so the bars, lists and strips that
// grow for it grow alike. Apple's guidance is 44pt for anything tapped; a
// button inside a bar that is itself that tall gets a little less, and a row
// in a list gets the same, since a list's rows sit edge to edge and the edge
// is where a finger misses.
namespace touchTarget
{
    constexpr int minimum = 44;     // anything standing on its own
    constexpr int button = 40;      // a button in a bar or a strip
    constexpr int listRow = 40;     // a row of a list
    constexpr int smallRow = 30;    // a row packed into a narrow strip (an effect slot, a send)
} // namespace touchTarget

// The part of the display a window may use: inside the status bar, the home
// indicator and the rounded corners.
inline juce::Rectangle<int> usableScreenArea()
{
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        return display->safeAreaInsets.subtractedFrom (display->userBounds.toNearestInt()).reduced (isTouchUi ? 4 : 0);

    return {};
}

// Two fingers scroll and zoom, one finger edits.
//
// An editor inside a viewport -- the piano roll, the playlist -- uses a
// one-finger drag for everything a mouse drag does there: moving a note,
// drawing one, a rubber band. So the viewport is told not to scroll under a
// dragging finger (see leaveDragsToContent), and the editor passes its mouse
// events through one of these first. When a second finger comes down the
// gesture the first one began is called off, and from there the two fingers
// move the viewport until both are lifted: the point between them drags the
// view, and -- if the editor gave an onPinch -- spreading or closing them
// zooms it, each axis on its own, about that same point.
//
// Each of mouseDown / mouseDrag / mouseUp returns true when the event was
// part of a scroll and the editor should do nothing with it.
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

    // cancelGesture undoes whatever the first finger's press started.
    bool mouseDown (const juce::MouseEvent& e, juce::Viewport* viewport,
                    const std::function<void()>& cancelGesture)
    {
        if (! isTouchUi)
            return false;

        const auto finger = e.source.getIndex();

        if (finger > 1)
            return true;   // a third finger is nobody's

        current[finger] = e.getScreenPosition();

        if (finger == 0)
        {
            down[0] = true;
            scrolling = swallowing = false;
            return false;
        }

        // Before the second finger is counted as down: calling the gesture
        // off may come back through mouseUp with this same event.
        if (! swallowing && cancelGesture)
            cancelGesture();

        down[1] = true;

        // Measured from where both fingers are now, not from where the
        // first one landed.
        swallowing = true;
        scrolling = viewport != nullptr;
        lastCentre = centre();
        startSpan = lastSpan = span();
        pinchingX = pinchingY = false;

        return true;
    }

    bool mouseDrag (const juce::MouseEvent& e, juce::Viewport* viewport)
    {
        if (! isTouchUi)
            return false;

        const auto finger = e.source.getIndex();

        if (finger > 1)
            return true;

        // In screen coordinates: the editor itself moves as it scrolls.
        current[finger] = e.getScreenPosition();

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

    bool mouseUp (const juce::MouseEvent& e)
    {
        if (! isTouchUi)
            return false;

        const auto finger = e.source.getIndex();

        if (finger > 1)
            return true;

        down[finger] = false;

        if (! swallowing)
            return false;

        // One finger left is not a scroll, and not a new gesture either:
        // nothing more happens until both are up.
        scrolling = false;
        swallowing = down[0] || down[1];
        return true;
    }

private:
    // Fingers closer than this along an axis are not measuring it.
    static constexpr int minimumSpan = 40;
    static constexpr int pinchThreshold = 24;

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
// can be dragged back from beyond the edge.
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

// A dialog brought up over everything else. On a touch screen the windows
// from useSystemTitleBar stay above the main one, and a dialog that did not
// would come up underneath them: modal, so nothing else answers, and out of
// reach under a mixer or a piano roll that cannot be closed either. The look
// and feel does this for the alerts JUCE makes; an AlertWindow constructed
// directly has to ask.
inline void keepAboveOtherWindows (juce::Component& dialog)
{
    if (! isTouchUi)
        return;

    // When it is shown rather than now: JUCE's own alerts set always-on-top
    // again after they are made, to whether the system reports any such
    // windows, which iOS never does.
    struct KeepOnTop : juce::ComponentListener
    {
        void componentVisibilityChanged (juce::Component& c) override
        {
            if (c.isVisible())
            {
                c.setAlwaysOnTop (true);
                c.toFront (true);
            }
        }
    };

    static KeepOnTop keepOnTop;
    dialog.addComponentListener (&keepOnTop);
    dialog.setAlwaysOnTop (true);
}

// After the screen turns, every window from useSystemTitleBar brought back
// inside it. iOS moves such a window so its centre keeps its place but keeps
// its size, so one laid out for the screen held sideways can hang off the
// edge of the screen held upright, with nothing to drag it back by. The main
// window, which is the whole screen, follows the turn by itself.
inline void keepWindowsOnScreen()
{
    if (! isTouchUi)
        return;

    // After iOS has moved them, whichever of us hears of the turn first.
    juce::MessageManager::callAsync ([]
    {
        const auto area = usableScreenArea();

        if (area.isEmpty())
            return;

        for (int i = juce::TopLevelWindow::getNumTopLevelWindows(); --i >= 0;)
            if (auto* window = dynamic_cast<juce::DocumentWindow*> (juce::TopLevelWindow::getTopLevelWindow (i)))
                if (window->isOnDesktop() && window->isAlwaysOnTop() && ! window->isFullScreen()
                    && window != juce::Desktop::getInstance().getKioskModeComponent())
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

// A menu line's chevron, drawn rather than set as text so it can be sized
// for a finger: pointing right on a line that opens a submenu, left on the
// header that goes back. As tall as `box`, half as wide.
inline void drawMenuChevron (juce::Graphics& g, juce::Rectangle<float> box, bool pointsRight)
{
    const auto b = box.withSizeKeepingCentre (box.getHeight() * 0.5f, box.getHeight());
    const auto tipX = pointsRight ? b.getRight() : b.getX();
    const auto tailX = pointsRight ? b.getX() : b.getRight();

    juce::Path p;
    p.startNewSubPath (tailX, b.getY());
    p.lineTo (tipX, b.getCentreY());
    p.lineTo (tailX, b.getBottom());
    g.strokePath (p, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// What a walked menu (showMenuForThisPlatform) puts in a line's shortcut
// text to say it opens a submenu; the look and feel draws a chevron for it.
inline juce::String submenuMarker()
{
    return juce::String (juce::CharPointer_UTF8 ("\xe2\x80\xba"));   // a single right-pointing angle quote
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

    // IDs of the lines a walked menu adds, well above any the app gives its
    // own items.
    inline constexpr int menuBackId = 0x7ffe0000;
    inline constexpr int menuDimId = 0x7ffe0001;
    inline constexpr int menuFirstSubmenuId = 0x7ffe0100;

    struct MenuLevel
    {
        juce::PopupMenu menu;
        juce::String title;
    };

    // The last menu in the trail, its submenus turned into lines that show
    // them in its place.
    inline void showMenuLevel (std::shared_ptr<std::vector<MenuLevel>> trail,
                               juce::PopupMenu::Options options,
                               std::function<void (int)> callback)
    {
        const auto level = trail->back();
        juce::PopupMenu shown;
        std::vector<MenuLevel> submenus;

        if (trail->size() > 1)
        {
            juce::PopupMenu::Item back (TRANS ("Back") + ": " + level.title);   // what a screen reader says
            back.itemID = menuBackId;
            back.customComponent = new MenuBackHeader (level.title);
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
                    submenus.push_back ({ *item.subMenu, item.text });
                    item.itemID = menuFirstSubmenuId + (int) submenus.size() - 1;
                    item.shortcutKeyDescription = submenuMarker();
                }

                item.subMenu.reset();
            }

            shown.addItem (std::move (item));
        }

        shown.showMenuAsync (options, [trail, options, callback, submenus] (int result)
        {
            if (result == menuBackId)
            {
                trail->pop_back();
                showMenuLevel (trail, options, callback);
            }
            else if (result >= menuFirstSubmenuId && result < menuFirstSubmenuId + (int) submenus.size())
            {
                trail->push_back (submenus[(size_t) (result - menuFirstSubmenuId)]);
                showMenuLevel (trail, options, callback);
            }
            else if (callback)
            {
                callback (result);
            }
        });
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
        flat.showMenuAsync (options, std::move (callback));
        return;
    }

    auto trail = std::make_shared<std::vector<detail::MenuLevel>>();
    trail->push_back ({ menu, {} });
    detail::showMenuLevel (trail, options, std::move (callback));
}

} // namespace carve::app
