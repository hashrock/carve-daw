#pragma once

#include <juce_dsp/juce_dsp.h>

#include "../plugin/PluginKernel.h"

namespace carve::kernels::saturation
{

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

    Saturation();

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // The halfband filters' delay: a sample and a bit.
    double latencySamples() const noexcept  { return oversampling.getLatencyInSamples(); }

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

    juce::dsp::Oversampling<float> oversampling;
    juce::AudioBuffer<float> dryBuffer;
    Tilt tilt[maxChannels];
    DCBlocker dcBlocker[maxChannels];
    double sampleRate = 44100.0;
};

} // namespace carve::kernels::saturation
