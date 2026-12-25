#include "PencilTaps.h"

#import <UIKit/UIKit.h>

// The older of the delegate's two calls, which every iOS this runs on makes:
// the newer one (17.5) adds only where the pencil hovers.
@interface CarvePencilTapDelegate : NSObject <UIPencilInteractionDelegate>
@end

@implementation CarvePencilTapDelegate

- (void) pencilInteractionDidTap: (UIPencilInteraction*) interaction
{
    juce::ignoreUnused (interaction);
    using namespace carve::app::touchsettings;

    // What the user picked for every app, in iPadOS's Settings. A palette or
    // a shortcut has nothing to stand for it here.
    auto byDefault = SystemTap::nothing;

    if (UIPencilInteraction.preferredTapAction == UIPencilPreferredActionSwitchEraser)
        byDefault = SystemTap::eraser;
    else if (UIPencilInteraction.preferredTapAction == UIPencilPreferredActionSwitchPrevious)
        byDefault = SystemTap::previousTool;

    carve::app::PencilTapTarget::tapped (tapMeaning (current(), byDefault));
}

@end

namespace carve::app
{

struct PencilTaps::Native
{
    explicit Native (juce::Component& window)
        : view ([static_cast<UIView*> (window.getWindowHandle()) retain]),
          delegate ([[CarvePencilTapDelegate alloc] init]),
          interaction ([[UIPencilInteraction alloc] init])
    {
        interaction.delegate = delegate;
        [view addInteraction: interaction];
    }

    ~Native()
    {
        [view removeInteraction: interaction];
        [interaction release];
        [delegate release];
        [view release];
    }

    UIView* view;
    CarvePencilTapDelegate* delegate;
    UIPencilInteraction* interaction;
};

PencilTaps::PencilTaps (juce::Component& window) : native (std::make_unique<Native> (window))
{
    juce::Desktop::getInstance().addGlobalMouseListener (this);
}

PencilTaps::~PencilTaps()
{
    juce::Desktop::getInstance().removeGlobalMouseListener (this);
}

void PencilTaps::mouseDown (const juce::MouseEvent& e)
{
    if (e.source.getType() == juce::MouseInputSource::InputSourceType::pen)
        PencilTapTarget::pencilTouched (e.eventComponent);
}

} // namespace carve::app
