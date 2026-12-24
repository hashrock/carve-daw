#pragma once

#include <array>

// The spectrum a video draws, from the sound around one moment of it. Worked
// out from the samples alone, nothing kept between frames, so a frame looks
// the same whichever one was drawn before it: on screen from the last samples
// played, in an export from the mixdown.
namespace carve::visual
{

constexpr int spectrumBands = 64;                              // log-spaced, spectrumLowHz to spectrumHighHz
constexpr double spectrumLowHz = 40.0, spectrumHighHz = 16000.0;

using SpectrumLevels = std::array<float, spectrumBands>;       // each 0..1

// How many samples the levels are worked out from: a window, and the few
// frames before it that the bars fall back from.
constexpr int spectrumWindow = 4096;
constexpr int spectrumSamplesNeeded = 15360;

// The levels at the end of `mono`, `count` samples (fewer than needed leave
// out the oldest frames).
SpectrumLevels spectrumAt (const float* mono, int count, double sampleRate);

} // namespace carve::visual
