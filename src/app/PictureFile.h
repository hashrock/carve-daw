#pragma once

#include <juce_graphics/juce_graphics.h>

namespace carve::app
{

// A picture from a file, the way up it was taken and no larger than
// `maxPixels` either way. A phone's camera saves every photo as the sensor
// lies and a note of which way it was held; JUCE's own loaders pass that
// over, and an upright photo comes out on its side. Invalid when the file is
// no picture this machine can read.
juce::Image loadPictureUpright (const juce::File&, int maxPixels);

// The file types it reads, for a file chooser. The Mac and iOS read a
// phone's HEIC too.
juce::String getPictureWildcard();

} // namespace carve::app
