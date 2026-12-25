#pragma once

#include "VisualRenderer.h"

// What a video draws from the song itself, over the pictures: the notes going
// by, the spectrum, words. Each draws only its own marks, on nothing, edged in
// a soft dark so they read on a pale picture as on a dark one. All of it is
// laid out in the frame's own pixels; the caller has moved and scaled `g`.
namespace carve::visual::overlay
{

// `words` as outlines in a font (see TextFonts.h), each made once: the glyphs
// are looked up on the message thread as a scene is built, and an export's
// thread only fills paths.
constexpr float wordHeight = 100.0f;   // the font height the paths are made at, baseline at 0
std::shared_ptr<const juce::Path> pathForWords (const juce::String& words, const juce::String& font = {},
                                                int weight = model::VisualLook::defaultWeight);

void drawPianoRoll (juce::Graphics&, const VisualScene&, const model::VisualHit&, double beat);
void drawSpectrum (juce::Graphics&, const VisualScene&, const model::VisualLook&, const SpectrumLevels&);
void drawText (juce::Graphics&, const VisualScene&, const model::VisualLook&);
juce::Rectangle<float> getTextBounds (const VisualScene&, const model::VisualLook&);

} // namespace carve::visual::overlay
