#pragma once

#include <functional>
#include <span>
#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace carve::visual
{

// An animated GIF, every frame composed onto the full canvas the way a
// browser shows it -- disposal methods, transparency and partial frames
// applied -- so a frame can be drawn on its own without knowing what came
// before it. JUCE's own GIF reader stops at the first image, which is right
// for a still and wrong for everything a visual sampler wants a GIF for.
struct DecodedAnimation
{
    std::vector<juce::Image> frames;
    std::vector<double> delaysSeconds;   // one per frame
};

// Nothing (no frames) when the data is not a GIF or is broken before its
// first frame; a file cut short after that keeps the frames it got.
// `maxWidth`/`maxHeight` shrink frames larger than that as they are decoded,
// so a 4K GIF costs what a 720p one does.
DecodedAnimation decodeGif (const void* data, size_t size, int maxWidth, int maxHeight);

// The same frames one at a time, at their own size, for whoever does not want
// them all in memory at once: a thousand of them can be gigabytes.
struct GifFrame
{
    const juce::Image& canvas;                    // composed; drawn over once onFrame returns
    double delaySeconds;
    std::span<const juce::PixelARGB> colourTable; // what this frame was drawn with, 256 always
};

// Until the end, or onFrame says false.
void readGifFrames (const void* data, size_t size, const std::function<bool (const GifFrame&)>& onFrame);

} // namespace carve::visual
