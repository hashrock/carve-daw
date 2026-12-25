#pragma once


#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::pitchshifter
{

// Moves a sound up or down by semitones without changing how long it lasts,
// with a port of Signalsmith Stretch (a phase vocoder, MIT;
// carve-core/src/effects/pitch_shifter). It works in overlapping
// blocks, so it is late by a block (0.12 s); that latency is fixed
// whatever the shift, and it is reported.
class PitchShifter
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carvePitchShifter", .name = "Pitch Shifter", .shortName = "Pitch" };

    // What tracktion's own pitch shifter is called in a song saved before
    // this one existed; it keeps the same parameter id and property.
    static constexpr const char* legacyXmlTypeName = "pitchShifter";

    static constexpr float maxSemitones = 24.0f;

    enum Parameter { semitones };
    static const std::array<ParameterInfo, 1> parameters;

    // Its editor: the one knob (plugins/EditorLayouts).
    static const layout::EditorLayout editorLayout;

    // What tracktion's did too: notes passing through follow the audio.
    static int midiTranspose (std::span<const float> p) noexcept  { return juce::roundToInt (p[semitones]); }

    // It delays what passes through, by what the port says (RustPort).
    static constexpr bool reportsLatency = true;
};

} // namespace carve::kernels::pitchshifter
