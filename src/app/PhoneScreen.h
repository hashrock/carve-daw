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
