#pragma once

#include "Portrait.h"

// The two kinds of drawing Portrait.h opens, for Portrait.cpp.
namespace carve::visual
{

std::unique_ptr<PortraitDrawing> openLayers (const juce::File&, const juce::String& path, PortraitDrawing::Problem&);
std::unique_ptr<PortraitDrawing> openPictures (const juce::File&, const juce::String& folder, PortraitDrawing::Problem&);

// Where a picture is not wholly clear.
juce::Rectangle<int> getOpaqueBounds (const juce::Image& argb);

namespace pictureparts
{
    inline juce::String mouth()  { return juce::String (juce::CharPointer_UTF8 ("口")); }
    inline juce::String eyes()   { return juce::String (juce::CharPointer_UTF8 ("目")); }
}

} // namespace carve::visual
