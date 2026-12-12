#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::saturation
{

// Twice the rate and back, through polyphase IIR halfband filters: what
// juce::dsp::Oversampling (2x, filterHalfBandPolyphaseIIR, not maximum
// quality) does, written out here so carve-core's port (src/effects/
// saturation.rs) can be the same arithmetic. The allpass coefficients are the
// ones JUCE's FilterDesign gives for those settings (transition 0.06 and
// -70dB up, 0.075 and -60dB down), as bits: they are constants, and a
// designer run on another platform's libm could round them differently.
//
// Unlike JUCE's, the filters' state is never snapped to zero (JUCE did that
// on Intel only), so every platform plays the same.
class HalfBand2x
{
public:
    static constexpr std::array<float, 5> upCoefficients {
        std::bit_cast<float> (0x3d99085du), std::bit_cast<float> (0x3ef9dd7eu), std::bit_cast<float> (0x3f662fc6u),
        std::bit_cast<float> (0x3e861dd5u), std::bit_cast<float> (0x3f33cf5fu) };
    static constexpr std::array<float, 4> downCoefficients {
        std::bit_cast<float> (0x3dc3fb69u), std::bit_cast<float> (0x3f187bb1u),
        std::bit_cast<float> (0x3ea76882u), std::bit_cast<float> (0x3f5c1081u) };

    // In samples at the outer rate, as Oversampling reported it (2.3396).
    static constexpr float latency = std::bit_cast<float> (0x4015bc13u);

    static constexpr int maxChannels = 2;

    // Room for maxBlock samples in, 2 * maxBlock at the inner rate. Not on
    // the audio thread.
    void prepare (int maxBlock);

    // `numSamples` of each channel up into the inner buffer, which the
    // caller then shapes in place (inner()), and back down into `channels`.
    void up (float* const* channels, int numChannels, int numSamples) noexcept;
    void down (float* const* channels, int numChannels, int numSamples) noexcept;
    float* inner (int channel) noexcept  { return buffer[(size_t) channel].data(); }

private:
    std::array<std::vector<float>, maxChannels> buffer;
    std::array<std::array<float, upCoefficients.size()>, maxChannels> upState {};
    std::array<std::array<float, downCoefficients.size()>, maxChannels> downState {};
    std::array<float, maxChannels> downDelay {};
};

// The gentle sibling of the Distortion: an asymmetric tanh waveshaper for
// warmth rather than grit, run at twice the rate so the harmonics it makes do
// not fold back down, with a tilt EQ after it and a DC blocker for the offset
// the asymmetry leaves.
class Saturation
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSaturation", .name = "Saturation", .shortName = "Sat" };

    enum Parameter { driveDb, tone, mix, outputDb };
    static const std::array<ParameterInfo, 4> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // The halfband filters' delay: a sample and a bit.
    double latencySamples() const noexcept  { return HalfBand2x::latency; }

private:
    struct Tilt
    {
        float process (float x, float lowGain, float highGain) noexcept
        {
            z += a * (x - z);
            return z * lowGain + (x - z) * highGain;
        }

        float a = 1.0f, z = 0.0f;
    };

    struct DCBlocker
    {
        float process (float x) noexcept
        {
            const auto y = x - x1 + r * y1;
            x1 = x;
            y1 = y;
            return y;
        }

        float r = 0.995f, x1 = 0.0f, y1 = 0.0f;
    };

    static constexpr int maxChannels = 2;

    HalfBand2x oversampling;
    std::array<std::vector<float>, maxChannels> dryBuffer;
    int capacity = 0;
    Tilt tilt[maxChannels];
    DCBlocker dcBlocker[maxChannels];
    double sampleRate = 44100.0;
};

} // namespace carve::kernels::saturation
