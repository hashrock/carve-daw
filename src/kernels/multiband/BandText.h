#pragma once

#include "../plugin/PluginKernel.h"

namespace carve::kernels::multiband
{

// How the multiband effects' parameters read.
inline juce::String dbText (float v)             { return juce::String (v, 1) + " dB"; }
inline float plainValue (const juce::String& s)  { return s.getFloatValue(); }

inline juce::String hzText (float v)
{
    return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz"
                       : juce::String (v * 0.001f, 2) + " kHz";
}

inline float hzValue (const juce::String& s)
{
    const auto v = s.getFloatValue();
    return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
}

} // namespace carve::kernels::multiband
