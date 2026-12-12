#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::effects
{

// "Low / High Pass": one 12dB/octave Butterworth filter, low-pass or
// high-pass.
//
// A state-variable filter (the trapezoidal kind), not a biquad: its
// coefficients can move every sample without the filter blowing up or
// clicking, so the cutoff is glided towards its target per sample and an
// automated sweep is smooth however fast it goes.
//
// Songs saved before this stored tracktion's filter, with its "mode" as the
// text "lowpass" or "highpass"; plugins/BuiltinEffects turns that into
// highPass when such a song is loaded.
class Filter
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveFilter", .name = "Low / High Pass", .shortName = "Filter" };

    enum Parameter { frequency, highPass };
    static const std::array<ParameterInfo, 2> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    double sampleRate = 44100.0;
    float smoothedHz = -1.0f;   // < 0: not yet set, start at the target
    float glide = 0.0f;
    float ic1[2] {}, ic2[2] {};
};

} // namespace carve::kernels::effects
