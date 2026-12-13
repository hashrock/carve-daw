#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "kernels/plugin/EditorLayout.h"
#include "kernels/plugin/Exchange.h"
#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// The Kick Designer's playing side as a kernel (kernels/plugin/PluginKernel.h):
// it plays the kick GabberKickPlugin renders from the patch, off the audio
// thread, and hands in through Shared.
//
// Note 36 plays the kick at the pitch it was designed; other notes repitch it,
// a sampler's way. One kick at a time: a new hit cuts the last with a few
// milliseconds of fade, since two of these overlapping is two
// limited-to-the-ceiling signals adding up.
class GabberKickKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveGabberKick", .name = "Kick Designer", .shortName = "Kick",
                                                .instrument = true, .takesMidi = true };

    // The patch is not automatable: it lives in the PLUGIN element as the
    // plugin's own properties.
    static const std::array<kernels::ParameterInfo, 0> parameters;

    // No knobs here: the table only names the help page, for the editor's
    // "?". The editor itself (GabberKickEditor: the knobs, the drive stages,
    // the waveform) is drawn by hand.
    static const kernels::layout::EditorLayout editorLayout;

    static constexpr int rootNote = 36;

    struct RenderedKick
    {
        std::vector<float> samples;
        double sampleRate = 44100.0, peak = 0.0;
        bool limited = false;
        std::uint64_t revision = 0;
    };

    struct Shared
    {
        kernels::Exchange<RenderedKick> kicks;
    };

    explicit GabberKickKernel (Shared& s) : shared (s) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    struct Voice
    {
        std::shared_ptr<const RenderedKick> kick;
        double position = 0.0, increment = 1.0, gain = 1.0;
        double fade = 1.0, fadeStep = 0.0;    // fadeStep 0: not fading out
    };

    void trigger (int note, float velocity, const std::shared_ptr<const RenderedKick>& live) noexcept;
    void renderVoices (float* out, int numSamples) noexcept;

    double sampleRate = 44100.0;
    std::array<Voice, 2> voices;
};

} // namespace carve::plugins
