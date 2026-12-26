#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// The touch build's flag and sizes, and the few touch helpers the look and
// feel (Fonts.h) draws or calls. TouchUi.h, which includes this, has the
// rest; these are apart so Fonts.h -- included nearly everywhere -- does not
// parse all of TouchUi.h for them.

namespace carve::app
{

// What differs on a screen that is touched rather than pointed at. Today that
// is the iOS and the Android build: one full-screen window, no window
// manager, no menu bar, and no right mouse button.
//
// CARVE_FORCE_TOUCH_UI (cmake -DCARVE_FORCE_TOUCH_UI=ON) builds the desktop
// app with the touch layout, for looking at it -- and clicking through it,
// a long mouse press standing in for a held finger -- without a simulator.
// Release builds never set it.
#if JUCE_IOS || JUCE_ANDROID || CARVE_FORCE_TOUCH_UI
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

// Set on an alert that fitAlertToPhone has laid out, for the look and feel,
// which draws it.
inline const juce::Identifier alertFitsPhone { "fitsPhone" };

// JUCE gives an alert at most 0.7 of the screen's width and one row for its
// buttons, however wide they are: on a phone a box of three ran off both its
// sides. There it gets nearly the whole width, and its buttons a line each
// where they do not fit side by side. JUCE lays an alert out as it is put
// together, so this comes after, when it is shown.
inline void fitAlertToPhone (juce::AlertWindow& alert)
{
    if (! isTouchUi)
        return;

    constexpr int phoneWidth = 600;   // PhoneLayout::appliesTo's
    constexpr int margin = 12, padding = 20, gap = 8;
    const auto screenWidth = alert.getParentWidth();
    const auto numButtons = alert.getNumButtons();

    if (screenWidth >= phoneWidth || numButtons == 0 || alert.getProperties().contains (alertFitsPhone))
        return;

    const auto width = screenWidth - 2 * margin;
    int widest = 0, top = alert.getHeight();

    for (int i = 0; i < numButtons; ++i)
    {
        widest = juce::jmax (widest, alert.getButton (i)->getWidth());
        top = juce::jmin (top, alert.getButton (i)->getY());
    }

    // The fields keep their heights, over the width there is now.
    for (auto* child : alert.getChildren())
        if (dynamic_cast<juce::Button*> (child) == nullptr)
            child->setBounds (padding, child->getY(), width - 2 * padding, child->getHeight());

    const auto rowWidth = (width - 2 * padding - (numButtons - 1) * gap) / numButtons;
    const bool oneRow = widest <= rowWidth;

    for (int i = 0; i < numButtons; ++i)
        if (oneRow)
            alert.getButton (i)->setBounds (padding + i * (rowWidth + gap), top, rowWidth, touchTarget::minimum);
        else
            alert.getButton (i)->setBounds (padding, top + i * (touchTarget::minimum + gap), width - 2 * padding, touchTarget::minimum);

    const auto rows = oneRow ? 1 : numButtons;
    const auto height = top + rows * (touchTarget::minimum + gap) - gap + padding;
    const auto screenHeight = alert.getParentHeight();

    // One with a field to type in keeps clear of the keyboard on the screen.
    const auto y = alert.containsAnyExtraComponents() ? juce::jmin (screenHeight / 10, screenHeight - height)
                                                      : (screenHeight - height) / 2;
    alert.getProperties().set (alertFitsPhone, true);
    alert.setBounds (margin, juce::jmax (0, y), width, height);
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

                if (auto* alert = dynamic_cast<juce::AlertWindow*> (&c))
                    fitAlertToPhone (*alert);
            }
        }
    };

    static KeepOnTop keepOnTop;
    dialog.addComponentListener (&keepOnTop);
    dialog.setAlwaysOnTop (true);
}

} // namespace carve::app
