#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The main window while it is laid out for a phone (PhoneLayout.h), for what
// has no way to ask it: the menus. Null on anything wider.
inline juce::Component::SafePointer<juce::Component>& phoneWindow()
{
    static juce::Component::SafePointer<juce::Component> window;
    return window;
}

// What takes the floating windows over on a phone (PhoneWindowTabs); null on
// anything wider. An interface, so that the windows need not link it.
struct PhoneWindowHost
{
    virtual ~PhoneWindowHost() = default;
    virtual void adopt (juce::DocumentWindow&) = 0;
    virtual void show (juce::DocumentWindow*) = 0;
};

inline PhoneWindowHost*& phoneWindowHost()
{
    static PhoneWindowHost* host = nullptr;
    return host;
}

// For a window that is open already and is asked for again. On a phone it may
// be hidden behind another's tab, where toFront alone does nothing.
inline void bringForward (juce::DocumentWindow& window)
{
    if (auto* host = phoneWindowHost())
        host->show (&window);
    else
        window.toFront (true);
}

// Clear of the few pixels JUCE keeps between a menu and the screen's edge.
constexpr int phoneMenuWidth (int screenWidth)  { return screenWidth - 8; }

// A menu's options, which on a phone put it along the bottom of the screen
// and as wide: beside what was pressed there is no room for one, and a long
// line ran off the edge. Anywhere else they are left as they are.
inline juce::PopupMenu::Options menuOptions (const juce::PopupMenu::Options& options)
{
    if (phoneWindow() == nullptr)
        return options;

    const auto screen = phoneWindow()->getScreenBounds();
    return options.withTargetScreenArea (screen.withTop (screen.getBottom() - 1))
                  .withPreferredPopupDirection (juce::PopupMenu::Options::PopupDirection::upwards)
                  .withMinimumWidth (phoneMenuWidth (screen.getWidth()))
                  .withMaximumNumColumns (1);
}

} // namespace carve::app
