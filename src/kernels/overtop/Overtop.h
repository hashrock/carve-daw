#pragma once

#include <array>
#include <atomic>
#include <span>

#include "../multiband/Crossover.h"
#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::overtop
{

// Overtop: three-band upward *and* downward compression, the trick behind the
// dense, bright, in-your-face sound that a plain compressor cannot get to.
//
// A normal compressor only pushes loud things down. This pushes quiet things
// up as well, in each band separately, which is what fills every gap in a
// sound: the tail of a snare comes up to meet its transient, the air above a
// pad stops dipping between notes, and a whole mix arrives sounding like it
// has been leaned on for an hour. Overdone it is a well-known kind of ugly,
// which is exactly why Depth is the knob nearest the front: at 25% it
// thickens, at 100% it is an effect.
//
// The shape, per band:
//
//        output dB
//            |          . downward, above the threshold (20:1 by default)
//            |       ..'
//            |    ..'
//            | ..'   <- upward, below it (4:1)
//            +----------------- input dB
//                 ^ threshold
//
// Both slopes meet at the threshold through a soft knee, so a signal sitting
// right at it does not chatter between the two.
//
// The crossover is Linkwitz-Riley 4th order, and the bands are put back
// together the way they have to be if the dry/wet control is going to mean
// anything: LR4 sums to an allpass rather than to the original signal, so the
// dry side of the mix is the *unprocessed sum of the same bands* rather than
// the input. Both halves then carry the same phase and the mix stays a
// crossfade instead of a comb filter. The high band goes through the low
// crossover's allpass on its way past, which is what keeps three bands aligned
// rather than two.
class Overtop
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveOvertop", .name = "Overtop", .shortName = "Overtop" };

    enum Parameter { depth, lowMidHz, midHighHz, thresholdDb, downwardRatio, upwardRatio,
                     attackMs, releaseMs, lowGainDb, midGainDb, highGainDb, maxUpwardDb, outputDb };
    static const std::array<ParameterInfo, 13> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    static constexpr int numBands = multiband::numBands;

    // What each band is hearing and what it is doing about it, for the
    // editor's display: a threshold is the one control that cannot be set
    // sensibly without seeing where the signal sits relative to it. Published
    // once per gain update, read on the message thread.
    struct Shared
    {
        std::atomic<float> bandLevelDb[numBands] { -100.0f, -100.0f, -100.0f };
        std::atomic<float> bandGainDb[numBands] { 0.0f, 0.0f, 0.0f };
    };

    // What carve-core's port hands back after a block (the band levels, then
    // the gains the curve gives them, in dB) into the Shared the editor
    // reads (kernels/plugin/RustPort.h).
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        for (size_t band = 0; band < (size_t) numBands && numBands + band < meters.size(); ++band)
        {
            s.bandLevelDb[band].store (meters[band], std::memory_order_relaxed);
            s.bandGainDb[band].store (meters[numBands + band], std::memory_order_relaxed);
        }
    }
};

} // namespace carve::kernels::overtop
