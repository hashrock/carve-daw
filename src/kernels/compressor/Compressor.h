#pragma once

#include <array>
#include <atomic>
#include <span>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::compressor
{

// The insert compressor ("compressor" in songs): feed-forward, stereo-linked,
// with a soft knee, and a sidechain that another track can drive.
//
// The detector follows the signal's power (mean square), rising at the
// Attack time and falling at the Release time, so it reads a level the way
// an ear does rather than jumping on every peak of a waveform; the gain
// computer turns how far that is over the threshold into reduction. A track
// feeding the sidechain (the trigger channel, after the two audio ones) is
// what the detector hears in place of the input, when Shared::useSidechain.
//
// The ids, properties, ranges and defaults are those of tracktion's
// compressor, which songs hold: Threshold as a gain, Ratio as its inverse
// (0 is infinity to one), and "input gain" as the detector's gain. The sound
// is our own.
class Compressor
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveCompressor", .name = "Compressor", .shortName = "Comp" };

    enum Parameter { threshold, ratio, attack, release, outputGain, detectorGain };
    static const std::array<ParameterInfo, 6> parameters;
    static const layout::EditorLayout editorLayout;

    struct Shared
    {
        // Set from the song (plugins::setSidechainTrigger): a sidechain source is
        // wired into the trigger channel.
        std::atomic<bool> useSidechain { false };

        // The most taken off in the last block, in dB, as zero or less.
        std::atomic<float> reductionDb { 0.0f };
    };

    explicit Compressor (Shared& s) : shared (s)  {}

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/effects/
    // compressor.rs numbers them: the reduction it reports into the meter,
    // and read back for --check-rust-ports; the sidechain switch in.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (! meters.empty())
            s.reductionDb.store (meters[0], std::memory_order_relaxed);
    }

    static std::array<float, 1> meterValues (const Shared& s) noexcept
    {
        return { s.reductionDb.load (std::memory_order_relaxed) };
    }

    struct PortBridge
    {
        static constexpr size_t numInputs = 1;

        explicit PortBridge (Shared& s) : shared (s)  {}

        void prepare (const ProcessSpec&)  { shared.reductionDb.store (0.0f, std::memory_order_relaxed); }

        void before (const ProcessBlock&, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = shared.useSidechain.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
        }

        void after (const ProcessBlock&) noexcept {}

        Shared& shared;
    };

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    Shared& shared;
    double sampleRate = 44100.0;
    float meanSquare = 0.0f;
};

} // namespace carve::kernels::compressor
