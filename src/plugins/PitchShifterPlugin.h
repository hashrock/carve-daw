#pragma once

#include "PluginType.h"
#include "kernels/pitchshifter/PitchShifter.h"

namespace carve::plugins
{

// Moves a sound up or down by semitones without changing how long it lasts;
// its sound is kernels::pitchshifter.
//
// It replaced tracktion's Pitch Shifter, whose only time-stretcher was
// SoundTouch (LGPL, which a statically linked App Store binary cannot honour).
// It keeps that plugin's parameter id and state property, so a song saved
// with the old one opens with its setting intact: the effect table maps the
// old type name ("pitchShifter") onto this plugin (EffectTypes.cpp).
struct PitchShifterPlugin : PluginType<kernels::pitchshifter::PitchShifter>
{

    static constexpr const char* legacyXmlTypeName = Kernel::legacyXmlTypeName;
    static constexpr float maxSemitones = Kernel::maxSemitones;
};

} // namespace carve::plugins
