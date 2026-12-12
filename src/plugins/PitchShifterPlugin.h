#pragma once

#include "KernelPlugin.h"
#include "kernels/pitchshifter/PitchShifter.h"

namespace carve::plugins
{

// Moves a sound up or down by semitones without changing how long it lasts;
// its sound is kernels::pitchshifter.
//
// tracktion has a Pitch Shifter of its own, and this replaces it. That one is
// a wrapper round the engine's TimeStretcher, whose only backend that comes
// with the engine is SoundTouch -- LGPL, which a statically linked App Store
// binary cannot honour (nobody can relink it). So no tracktion
// time-stretcher is compiled in at all.
//
// It keeps the engine plugin's parameter id and state property, so a song
// saved with the old one opens with its setting intact: EditSync maps the old
// type name ("pitchShifter") onto this plugin.
class PitchShifterPlugin final : public KernelPlugin<kernels::pitchshifter::PitchShifter>
{
public:
    using KernelPlugin::KernelPlugin;

    static constexpr const char* legacyXmlTypeName = Kernel::legacyXmlTypeName;
    static constexpr float maxSemitones = Kernel::maxSemitones;
};

} // namespace carve::plugins
