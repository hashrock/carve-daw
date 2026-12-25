#include "PhotosAndSharing.h"

#import <PhotosUI/PhotosUI.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface CarvePhotoChooser : NSObject <PHPickerViewControllerDelegate, UIAdaptivePresentationControllerDelegate>
{
    std::function<void (juce::File)> onChosen;
}
- (instancetype) initWithCallback: (std::function<void (juce::File)>) callback;
- (void) finishWith: (juce::File) file;
@end

@implementation CarvePhotoChooser

- (instancetype) initWithCallback: (std::function<void (juce::File)>) callback
{
    if ((self = [super init]))
        onChosen = std::move (callback);

    return self;
}

// Told once, and the end of this object: choosePhoto kept it until now, as a
// picker does not hold on to its delegate.
- (void) finishWith: (juce::File) file
{
    if (auto callback = std::exchange (onChosen, nullptr))
    {
        callback (file);
        [self autorelease];
    }
}

- (void) picker: (PHPickerViewController*) picker didFinishPicking: (NSArray<PHPickerResult*>*) results
{
    [picker dismissViewControllerAnimated: YES completion: nil];
    NSItemProvider* provider = results.firstObject.itemProvider;

    if (provider == nil || ! [provider hasItemConformingToTypeIdentifier: UTTypeImage.identifier])
        return [self finishWith: juce::File()];

    [provider loadFileRepresentationForTypeIdentifier: UTTypeImage.identifier
                                    completionHandler: ^(NSURL* url, NSError*)
    {
        // Gone as this returns, and this is not the main thread.
        juce::File copy;

        if (url != nil)
        {
            const juce::File given (juce::String::fromUTF8 (url.path.UTF8String));
            copy = juce::File::createTempFile (given.getFileExtension());

            if (! given.copyFileTo (copy))
                copy = juce::File();
        }

        dispatch_async (dispatch_get_main_queue(), ^{ [self finishWith: copy]; });
    }];
}

// Swiped away rather than cancelled.
- (void) presentationControllerDidDismiss: (UIPresentationController*) controller
{
    juce::ignoreUnused (controller);
    [self finishWith: juce::File()];
}

@end

namespace carve::app
{

namespace
{
    UIViewController* controllerOver (juce::Component& component)
    {
        auto* peer = component.getPeer();
        UIView* view = peer != nullptr ? (UIView*) peer->getNativeHandle() : nil;
        UIViewController* controller = view.window.rootViewController;

        while (controller.presentedViewController != nil)
            controller = controller.presentedViewController;

        return controller;
    }
}

void choosePhoto (juce::Component& from, std::function<void (juce::File)> onChosen)
{
    @autoreleasepool
    {
        UIViewController* controller = controllerOver (from);

        if (controller == nil)
            return onChosen (juce::File());

        PHPickerConfiguration* configuration = [[[PHPickerConfiguration alloc] init] autorelease];
        configuration.filter = PHPickerFilter.imagesFilter;
        configuration.selectionLimit = 1;

        PHPickerViewController* picker = [[[PHPickerViewController alloc] initWithConfiguration: configuration] autorelease];
        CarvePhotoChooser* chooser = [[CarvePhotoChooser alloc] initWithCallback: std::move (onChosen)];   // lets itself go
        picker.delegate = chooser;
        [controller presentViewController: picker animated: YES completion: nil];
        picker.presentationController.delegate = chooser;
    }
}

void shareFile (juce::Component& from, const juce::File& file)
{
    @autoreleasepool
    {
        UIViewController* controller = controllerOver (from);

        if (controller == nil)
            return;

        NSURL* url = [NSURL fileURLWithPath: [NSString stringWithUTF8String: file.getFullPathName().toRawUTF8()]];
        UIActivityViewController* sheet = [[[UIActivityViewController alloc] initWithActivityItems: @[ url ]
                                                                            applicationActivities: nil] autorelease];

        // A popover on the iPad, which has to be told what it points at.
        UIView* view = (UIView*) from.getPeer()->getNativeHandle();
        const auto area = from.getTopLevelComponent()->getLocalArea (&from, from.getLocalBounds());
        sheet.popoverPresentationController.sourceView = view;
        sheet.popoverPresentationController.sourceRect = CGRectMake (area.getX(), area.getY(), area.getWidth(), area.getHeight());
        [controller presentViewController: sheet animated: YES completion: nil];
    }
}

} // namespace carve::app
