#include "WindowSeen.h"

#if JUCE_IOS
 #import <UIKit/UIKit.h>
#else
 #import <AppKit/AppKit.h>
#endif

namespace carve::app
{

bool isWindowSeen (const juce::Component& c)
{
    if (! c.isShowing())
        return false;

   #if JUCE_IOS
    // Inactive is still on screen: Control Centre pulled down, or another
    // app beside it in focus.
    if (auto* view = static_cast<UIView*> (c.getWindowHandle()))
        if (auto* scene = view.window.windowScene)
            return scene.activationState != UISceneActivationStateBackground;
    return UIApplication.sharedApplication.applicationState != UIApplicationStateBackground;
   #else
    if (auto* view = static_cast<NSView*> (c.getWindowHandle()))
        if (auto* window = view.window)
            return (window.occlusionState & NSWindowOcclusionStateVisible) != 0;
    return true;
   #endif
}

} // namespace carve::app
