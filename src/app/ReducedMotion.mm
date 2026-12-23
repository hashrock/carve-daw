#include "ReducedMotion.h"

#include <TargetConditionals.h>

#if TARGET_OS_IPHONE
 #import <UIKit/UIKit.h>
#else
 #import <AppKit/AppKit.h>
#endif

namespace carve::app
{

bool isMotionReduced()
{
   #if TARGET_OS_IPHONE
    return UIAccessibilityIsReduceMotionEnabled();
   #else
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
   #endif
}

} // namespace carve::app
