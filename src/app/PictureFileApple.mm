#include "PictureFile.h"

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

namespace carve::app
{

juce::Image loadPictureUpright (const juce::File& file, int maxPixels)
{
    @autoreleasepool
    {
        NSURL* url = [NSURL fileURLWithPath: [NSString stringWithUTF8String: file.getFullPathName().toRawUTF8()]];
        CGImageSourceRef source = CGImageSourceCreateWithURL ((CFURLRef) url, nullptr);

        if (source == nullptr)
            return {};

        NSDictionary* options = @{ (NSString*) kCGImageSourceCreateThumbnailFromImageAlways: @YES,
                                   (NSString*) kCGImageSourceCreateThumbnailWithTransform: @YES,
                                   (NSString*) kCGImageSourceThumbnailMaxPixelSize: @(maxPixels) };
        CGImageRef picture = CGImageSourceCreateThumbnailAtIndex (source, 0, (CFDictionaryRef) options);
        CFRelease (source);

        if (picture == nullptr)
            return {};

        // Into JUCE's by way of a PNG: its own picture of a CGImage is not
        // something it offers.
        NSMutableData* png = [NSMutableData data];
        juce::Image image;

        if (CGImageDestinationRef destination = CGImageDestinationCreateWithData ((CFMutableDataRef) png, CFSTR ("public.png"), 1, nullptr))
        {
            CGImageDestinationAddImage (destination, picture, nullptr);

            if (CGImageDestinationFinalize (destination))
                image = juce::ImageFileFormat::loadFrom ([png bytes], (size_t) [png length]);

            CFRelease (destination);
        }

        CGImageRelease (picture);
        return image;
    }
}

juce::String getPictureWildcard()  { return "*.png;*.jpg;*.jpeg;*.gif;*.heic"; }

} // namespace carve::app
