#include "Haptics.h"

#import <UIKit/UIKit.h>

namespace carve::app
{

void hapticTap()
{
    @autoreleasepool
    {
        auto* generator = [[[UIImpactFeedbackGenerator alloc] initWithStyle: UIImpactFeedbackStyleMedium] autorelease];
        [generator impactOccurred];
    }
}

} // namespace carve::app
