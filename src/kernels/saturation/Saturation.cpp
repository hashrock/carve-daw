#include "Saturation.h"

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

Saturation::Saturation()
    // 2x, polyphase IIR halfband: the cheap option, and its latency is a
    // couple of samples rather than the FIR's tens.
    : oversampling (maxChannels, 1, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, false)
{
}

void Saturation::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;

    // The only allocations, made here so process never has to. A block
    // longer than this is processed in pieces rather than trusted not to
    // happen.
    const auto capacity = juce::jmax (1, spec.maxBlockSize);
    oversampling.initProcessing ((size_t) capacity);
    oversampling.reset();
    dryBuffer.setSize (maxChannels, capacity);
}

void Saturation::process (const ProcessBlock& block) noexcept
{
    const auto numChannels = juce::jmin (maxChannels, block.numChannels);
    const auto capacity = dryBuffer.getNumSamples();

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

        for (int channel = 0; channel < numChannels; ++channel)
            dryBuffer.copyFrom (channel, 0, block.channels[channel] + start, numSamples);

        // The wet path is shaped in place at 2x, then brought back down. The
        // dry copy is not delayed to match: the halfband's latency is under
        // two samples, so the comb it makes against the dry sits above 10kHz
        // and only at a partial mix -- not worth a delay line.
        std::array<float*, maxChannels> wetChannels {};
        for (int channel = 0; channel < numChannels; ++channel)
            wetChannels[(size_t) channel] = block.channels[channel] + start;

        juce::dsp::AudioBlock<float> wetBlock (wetChannels.data(), (size_t) numChannels, (size_t) numSamples);

        auto upsampled = oversampling.processSamplesUp (wetBlock);

        for (size_t channel = 0; channel < upsampled.getNumChannels(); ++channel)
        {
            auto* samples = upsampled.getChannelPointer (channel);

            for (size_t i = 0; i < upsampled.getNumSamples(); ++i)
                samples[i] = shape (samples[i]);
        }

        oversampling.processSamplesDown (wetBlock);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto* samples = block.channels[channel] + start;
            const auto* dry = dryBuffer.getReadPointer (channel);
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
