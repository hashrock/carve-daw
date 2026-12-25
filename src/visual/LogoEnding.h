#pragma once

#include <juce_graphics/juce_graphics.h>

namespace carve::visual
{

// What a video can end with: Carve's name coming together out of one line, on
// black. Drawn, not played, so that it is the same wherever the video is made
// and at whatever size.
constexpr double logoSeconds = 4.2;

// The moment `seconds` into it, in the middle of `area`: which is filled with
// black first, unless what is there is to be seen behind the first lines.
void drawLogoEnding (juce::Graphics&, juce::Rectangle<float> area, double seconds, bool onBlack = true);

} // namespace carve::visual
