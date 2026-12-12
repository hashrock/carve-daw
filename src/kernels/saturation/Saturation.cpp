#include "Saturation.h"

#include <algorithm>
#include <cmath>

namespace carve::kernels::saturation
{

namespace
{
    // How far off-centre the tanh sits. Enough for the even harmonics to be
    // audible at moderate drive, not so much that the waveform visibly leans.
    constexpr float shaperBias = 0.25f;

    // Where the tilt pivots, and how much it can lean either way.
    constexpr double tiltCrossoverHz = 1000.0;
    constexpr float tiltRangeDb = 6.0f;

    constexpr double dcBlockerHz = 10.0;

    // The tanh is shifted by the bias and re-centred so silence stays at zero,
    // then normalised the same way the distortion is: unity in is unity out
    // once drive is past 0dB, so turning drive up gets thicker rather than
    // louder and the mix control blends rather than fades.
    struct Shaper
    {
        explicit Shaper (float driveGain) noexcept
            : gain (driveGain),
              offset (std::tanh (shaperBias)),
              scale (1.0f / (std::tanh (juce::jmax (1.0f, driveGain) + shaperBias) - std::tanh (shaperBias)))
        {
        }

        float operator() (float x) const noexcept
        {
            return (std::tanh (x * gain + shaperBias) - offset) * scale;
        }

        float gain, offset, scale;
    };

    juce::String percentText (float v)          { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 4> Saturation::parameters {{
    { "drive", "driveDb", NEEDS_TRANS ("Drive"), 0.0f, 36.0f, 0.0f, 1.0f, 8.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v)) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
    { "tone", "tone", NEEDS_TRANS ("Tone"), -1.0f, 1.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)
      {
          const auto percent = juce::roundToInt (v * 100.0f);
          return (percent > 0 ? "+" : "") + juce::String (percent) + "%";
      },
      percentValue },
    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, percentText, percentValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // The shaper's curve first: its lean is what the asymmetry is. The
    // negative side reaches past -1 (the bias is re-centred, not clipped), so
    // the axes go to 2 to show it rather than cut it off.
    constexpr Item saturationItems[] {
        graph ("curve", GraphAxes::amplitude, -2.0f, 2.0f),
        section ("Drive", 0, true),
            knob (Saturation::driveDb, "Drive", Size::large), knob (Saturation::tone, "Tone", Size::medium),
        section ("Output", 0, true),
            knob (Saturation::mix, "Mix", Size::medium), knob (Saturation::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout Saturation::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "saturation", .parameters = parameters, .items = saturationItems
};

void HalfBand2x::prepare (int maxBlock)
{
    for (auto& channel : buffer)
        channel.assign ((size_t) (2 * maxBlock), 0.0f);

    upState = {};
    downState = {};
    downDelay = {};
}

namespace
{
    // A cascade of first-order allpass sections (in z^-2, at the inner
    // rate), as Oversampling2TimesPolyphaseIIR runs them.
    template <size_t N>
    float allpasses (const std::array<float, N>& coefficients, float* state, size_t from, size_t to, float input) noexcept
    {
        for (auto n = from; n < to; ++n)
        {
            const auto alpha = coefficients[n];
            const auto output = alpha * input + state[n];
            state[n] = input - alpha * output;
            input = output;
        }

        return input;
    }
} // namespace

void HalfBand2x::up (float* const* channels, int numChannels, int numSamples) noexcept
{
    constexpr auto numStages = upCoefficients.size();
    constexpr auto directStages = numStages - numStages / 2;

    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto* out = buffer[(size_t) channel].data();
        auto* state = upState[(size_t) channel].data();
        const auto* samples = channels[channel];

        for (int i = 0; i < numSamples; ++i)
        {
            out[i << 1] = allpasses (upCoefficients, state, 0, directStages, samples[i]);
            out[(i << 1) + 1] = allpasses (upCoefficients, state, directStages, numStages, samples[i]);
        }
    }
}

void HalfBand2x::down (float* const* channels, int numChannels, int numSamples) noexcept
{
    constexpr auto numStages = downCoefficients.size();
    constexpr auto directStages = numStages - numStages / 2;

    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto* in = buffer[(size_t) channel].data();
        auto* state = downState[(size_t) channel].data();
        auto* samples = channels[channel];
        auto delay = downDelay[(size_t) channel];

        for (int i = 0; i < numSamples; ++i)
        {
            const auto directOut = allpasses (downCoefficients, state, 0, directStages, in[i << 1]);
            const auto delayedOut = allpasses (downCoefficients, state, directStages, numStages, in[(i << 1) + 1]);

            samples[i] = (delay + directOut) * 0.5f;
            delay = delayedOut;
        }

        downDelay[(size_t) channel] = delay;
    }
}

void Saturation::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;

    // The only allocations, made here so process never has to. A block
    // longer than this is processed in pieces rather than trusted not to
    // happen.
    capacity = juce::jmax (1, spec.maxBlockSize);
    oversampling.prepare (capacity);

    for (auto& channel : dryBuffer)
        channel.assign ((size_t) capacity, 0.0f);
}

void Saturation::process (const ProcessBlock& block) noexcept
{
    const auto numChannels = juce::jmin (maxChannels, block.numChannels);

    if (numChannels == 0 || capacity == 0)
        return;

    const Shaper shape (dbToGain (block.parameters[driveDb]));
    const auto tiltAmount = block.parameters[tone];
    const auto lowGain = dbToGain (-tiltRangeDb * tiltAmount);
    const auto highGain = dbToGain (tiltRangeDb * tiltAmount);
    const auto wet = block.parameters[mix];
    const auto outGain = dbToGain (block.parameters[outputDb]);

    const auto tiltCoefficient = (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi
                                                          * tiltCrossoverHz / sampleRate));
    const auto dcCoefficient = (float) (1.0 - 2.0 * juce::MathConstants<double>::pi
                                              * dcBlockerHz / sampleRate);

    for (int channel = 0; channel < numChannels; ++channel)
    {
        tilt[channel].a = tiltCoefficient;
        dcBlocker[channel].r = dcCoefficient;
    }

    for (int start = 0; start < block.numSamples; start += capacity)
    {
        const auto numSamples = juce::jmin (capacity, block.numSamples - start);

        std::array<float*, maxChannels> wetChannels {};
        for (int channel = 0; channel < numChannels; ++channel)
        {
            wetChannels[(size_t) channel] = block.channels[channel] + start;
            std::copy_n (wetChannels[(size_t) channel], numSamples, dryBuffer[(size_t) channel].data());
        }

        // The wet path is shaped at 2x, then brought back down in place. The
        // dry copy is not delayed to match: the halfband's latency is under
        // two samples, so the comb it makes against the dry sits above 10kHz
        // and only at a partial mix -- not worth a delay line.
        oversampling.up (wetChannels.data(), numChannels, numSamples);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* samples = oversampling.inner (channel);

            for (int i = 0; i < 2 * numSamples; ++i)
                samples[i] = shape (samples[i]);
        }

        oversampling.down (wetChannels.data(), numChannels, numSamples);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* samples = wetChannels[(size_t) channel];
            const auto* dry = dryBuffer[(size_t) channel].data();
            auto& t = tilt[channel];
            auto& blocker = dcBlocker[channel];

            for (int i = 0; i < numSamples; ++i)
            {
                const auto shaped = blocker.process (t.process (samples[i], lowGain, highGain));
                samples[i] = (dry[i] * (1.0f - wet) + shaped * wet) * outGain;
            }
        }
    }
}

} // namespace carve::kernels::saturation
