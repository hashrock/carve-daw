#include "PictureFile.h"

namespace carve::app
{

juce::Image loadPictureUpright (const juce::File& file, int maxPixels)
{
    auto image = juce::ImageFileFormat::loadFrom (file);
    const auto longest = juce::jmax (image.getWidth(), image.getHeight());

    return longest > maxPixels ? image.rescaled (juce::jmax (1, image.getWidth() * maxPixels / longest),
                                                 juce::jmax (1, image.getHeight() * maxPixels / longest),
                                                 juce::Graphics::highResamplingQuality)
                               : image;
}

juce::String getPictureWildcard()  { return "*.png;*.jpg;*.jpeg;*.gif"; }

} // namespace carve::app
