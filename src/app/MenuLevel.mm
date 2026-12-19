#include "MenuLevel.h"

#import <UIKit/UIKit.h>

namespace carve::app
{

void keepMenuAboveWindows (juce::Component& menu)
{
    // Inside another component it has no window of its own to raise.
    if (! menu.isOnDesktop())
        return;

    // JUCE's level for a window that stays on top is UIWindowLevelAlert.
    if (auto* view = static_cast<UIView*> (menu.getWindowHandle()))
        view.window.windowLevel = UIWindowLevelAlert + 1;
}

} // namespace carve::app
