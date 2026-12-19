#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <span>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"
#include "Crossover.h"

namespace carve::kernels::multiband
{

// The Multiband Compressor: a compressor of its own on the low, the mid and
// the high band, each with a switch for what its detector hears.
//
// The switch is what it is for. With a kick on the sidechain and only the
// Low band listening to it, the kick pushes the bottom of a bass out of its
// way while the bass's mids -- where the line is heard -- carry on: ducking
// the whole bass takes the melody away with the mud. The other bands hear
// themselves, so they can still be evened out, or left alone at 1:1.
//
// Each band works as the insert Compressor does (kernels/compressor): the
// detector follows the power, the gain computer has a soft knee. A listening
// band hears the sidechain whole, not its own slice of it: a kick's click
// counts too, and the level set against the threshold is the kick's own.
// With nothing on the sidechain every band hears itself, whatever its switch.
class MultibandCompressor
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveMultibandComp", .name = "Multiband Compressor", .shortName = "MB Comp" };

    // Per band, in this order from its first (parameterOf).
    enum BandParameter { thresholdDb, ratio, attackMs, releaseMs, gainDb, sidechainOn, parametersPerBand };
    enum Parameter { lowMidHz, midHighHz, firstBandParameter,
                     sidechainDb = firstBandParameter + numBands * parametersPerBand, outputDb, numParameters };

    static constexpr int parameterOf (int band, BandParameter p)  { return firstBandParameter + band * parametersPerBand + p; }

    static const std::array<ParameterInfo, numParameters> parameters;
    static const layout::EditorLayout editorLayout;

    // How many Shared::listenTo picks from.
    static constexpr int previewBands = numBands;

    struct Shared
    {
        // Set from the song (plugins::setSidechainTrigger): a sidechain source is
        // wired into the trigger channel.
        std::atomic<bool> useSidechain { false };

        // What comes out, for the window's pictures (plugins::EffectPreviewer):
        // 0 the whole sound, 1 to 3 one band alone, 4 to 6 the same band as
        // it was before its compression. Never set on one that plays.
        std::atomic<int> listenTo { 0 };

        // The most taken off in the last block, in dB, as zero or less: each
        // band's, and the most of the three.
        std::atomic<float> bandReductionDb[numBands] { 0.0f, 0.0f, 0.0f };
        std::atomic<float> reductionDb { 0.0f };

        // What a picture of listenTo's band shows.
        float heardReductionDb() const noexcept
        {
            const auto listen = listenTo.load (std::memory_order_relaxed);
            return (listen == 0 ? reductionDb : bandReductionDb[(listen - 1) % numBands]).load (std::memory_order_relaxed);
        }
    };

    explicit MultibandCompressor (Shared& s) : shared (s)  {}

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/effects/
    // multiband_compressor.rs numbers them.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < (size_t) numBands)
            return;
        auto most = 0.0f;
        for (size_t band = 0; band < (size_t) numBands; ++band)
        {
            s.bandReductionDb[band].store (meters[band], std::memory_order_relaxed);
            most = std::min (most, meters[band]);
        }
        s.reductionDb.store (most, std::memory_order_relaxed);
    }

    static std::array<float, numBands> meterValues (const Shared& s) noexcept
    {
        return { s.bandReductionDb[0].load (std::memory_order_relaxed), s.bandReductionDb[1].load (std::memory_order_relaxed),
                 s.bandReductionDb[2].load (std::memory_order_relaxed) };
    }

    struct PortBridge
    {
        static constexpr size_t numInputs = 2;

        explicit PortBridge (Shared& s) : shared (s)  {}

        void prepare (const ProcessSpec&)  { publishMeters (shared, std::array<float, numBands> {}); }

        void before (const ProcessBlock&, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = shared.useSidechain.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
            inputs[1] = (float) shared.listenTo.load (std::memory_order_relaxed);
        }

        void after (const ProcessBlock&) noexcept {}

        Shared& shared;
    };

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    static constexpr int maxChannels = 2;

    Shared& shared;
    double sampleRate = 44100.0;
    GlidingCorners corners;
    Splitter splitters[maxChannels];
    float meanSquare[numBands] {};
};

} // namespace carve::kernels::multiband
