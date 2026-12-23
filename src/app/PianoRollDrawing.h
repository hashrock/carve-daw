#pragma once

#include <cmath>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"

// What the roll, its ruler and its lane draw alike: kept in one place so the
// three cannot drift apart about where a bar line falls or what colour a note
// is.

namespace carve::app::pianoroll
{

// Grid positions land on thirds for triplet grids, so exact comparisons
// against bar/beat boundaries need a tolerance. remainder() (unlike fmod)
// is signed and centred on zero, which makes one comparison enough on both
// sides of the boundary.
inline bool isMultipleOf (double beat, double unit)
{
    return std::abs (std::remainder (beat, unit)) < 1.0e-6;
}

// The one note colour, at full velocity. Everything quieter is derived
// from it by noteColourFor (in PianoRollComponent.cpp).
inline juce::Colour noteColour()  { return palette::strongAccent(); }

} // namespace carve::app::pianoroll
