#pragma once

#include <atomic>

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

    struct Shared
    {
        // Set by the plugin from the song (MixerSync): a sidechain source is
        // wired into the trigger channel.
        std::atomic<bool> useSidechain { false };

        // The most taken off in the last block, in dB, as zero or less.
        std::atomic<float> reductionDb { 0.0f };
    };

    explicit Compressor (Shared& s) : shared (s)  {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    Shared& shared;
    double sampleRate = 44100.0;
    float meanSquare = 0.0f;
};

} // namespace carve::kernels::compressor
