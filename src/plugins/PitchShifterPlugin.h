#pragma once

#include "PluginType.h"
#include "kernels/pitchshifter/PitchShifter.h"
#include "kernels/plugin/RustPort.h"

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
//
// The sound: carve-core's port of kernels::pitchshifter::PitchShifter (its
// stretcher and FFT included) where the build links carve-core, the C++
// itself where it does not (kernels/plugin/RustPort.h).
using PitchShifterKernel = kernels::Ported<kernels::pitchshifter::PitchShifter>;

struct PitchShifterPlugin : PluginType<PitchShifterKernel>
{
    static constexpr const char* legacyXmlTypeName = kernels::pitchshifter::PitchShifter::legacyXmlTypeName;
    static constexpr float maxSemitones = kernels::pitchshifter::PitchShifter::maxSemitones;
};

} // namespace carve::plugins
