#pragma once

#include <cmath>

#include <juce_core/juce_core.h>

namespace carve::app
{

// A fader's travel (0..1) against dB: tracktion's volume taper
// (decibelsToVolumeFaderPosition and back), which the songs' fader
// positions have always meant and carve-core's mixer reads the same way
// (mixer.rs, fader_position). Top of the travel is +6 dB; 0 is silence.
inline float dbToFaderPosition (float db)
{
    return db > -100.0f ? std::exp ((db - 6.0f) * (1.0f / 20.0f)) : 0.0f;
}

inline float faderPositionToDb (float position)
{
    return position > 0.0f ? 20.0f * std::log (position) + 6.0f : -100.0f;
}

// A level as every readout beside a fader has it, without the unit.
inline juce::String formatDb (float db)
{
    return db > -100.0f ? juce::String (db, 1) : juce::String ("-inf");
}

} // namespace carve::app
