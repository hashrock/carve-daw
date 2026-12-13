#pragma once

#include <memory>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::pitchshifter
{

// Moves a sound up or down by semitones without changing how long it lasts,
// with Signalsmith Stretch (a phase vocoder, MIT). It works in overlapping
// blocks, so it is late by a block (0.12 s); that latency is fixed
// whatever the shift, and it is reported.
//
// carve-core has this line for line, the stretcher and its FFT included
// (carve-core/src/effects/pitch_shifter); the app plays that one
// (plugins/PitchShifterPlugin.h). This file is what it is checked against.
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

    PitchShifter();
    ~PitchShifter();

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    double latencySamples() const noexcept  { return latency; }

private:
    // The stretcher is a large template; keeping it behind a pointer keeps
    // its headers out of everything that includes this one.
    struct Stretcher;
    std::unique_ptr<Stretcher> stretcher;
    double latency = 0.0;
};

} // namespace carve::kernels::pitchshifter
