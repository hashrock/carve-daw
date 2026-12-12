#include "Bitcrusher.h"

namespace carve::kernels::bitcrusher
{

namespace
{
    constexpr float minBits = 1.0f, maxBits = 16.0f;
    constexpr float minRateHz = 200.0f, maxRateHz = 48000.0f;

    // Quantise onto a grid of 2^(bits-1) steps either side of zero. A real
    // bit count makes the step size continuous; at one bit the signal is
    // just its sign, a square wave of whatever came in.
    float quantise (float x, float stepsPerUnit) noexcept
    {
        return std::round (juce::jlimit (-1.0f, 1.0f, x) * stepsPerUnit) / stepsPerUnit;
    }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 4> Bitcrusher::parameters {{
    { "bits", "bits", NEEDS_TRANS ("Bits"), minBits, maxBits, 0.0f, 1.0f, 8.0f,
      [] (float v)               { return juce::String (v, 1) + " bit"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "rate", "rateHz", NEEDS_TRANS ("Rate"), minRateHz, maxRateHz, 0.0f, 0.3f, 11025.0f,
      [] (float v)
      {
          return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz"
                             : juce::String (v / 1000.0f, 1) + " kHz";
      },
      [] (const juce::String& s)
      {
          const auto v = s.getFloatValue();
          return s.containsIgnoreCase ("k") ? v * 1000.0f : v;
      } },

    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },

    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // The two stages, then what is done with the result.
    constexpr Item bitcrusherItems[] {
        section ("Crush", 0, true),
            knob (Bitcrusher::bits, "Bits", Size::large), knob (Bitcrusher::rateHz, "Rate", Size::large),
        section ("Output", 0, true),
            knob (Bitcrusher::mix, "Mix", Size::medium), knob (Bitcrusher::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout Bitcrusher::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "bitcrusher", .parameters = parameters, .items = bitcrusherItems
};

void Bitcrusher::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void Bitcrusher::process (const ProcessBlock& block) noexcept
{
    const auto bitDepth = juce::jlimit (minBits, maxBits, block.parameters[bits]);
    const auto stepsPerUnit = std::pow (2.0f, bitDepth - 1.0f);
    const auto wet = block.parameters[mix];
    const auto outGain = dbToGain (block.parameters[outputDb]);

    // How far through one held sample each output sample moves. At or above
    // the host rate that is a full step every sample: no decimation at all.
    const auto increment = juce::jlimit (0.0, 1.0, (double) block.parameters[rateHz] / sampleRate);

    const auto numChannels = juce::jmin (2, block.numChannels);

    for (int i = 0; i < block.numSamples; ++i)
    {
        holdPhase += increment;
        const auto takeSample = holdPhase >= 1.0;

        if (takeSample)
            holdPhase -= std::floor (holdPhase);

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto& sample = block.channels[channel][i];
            const auto dry = sample;

            if (takeSample)
                held[channel] = quantise (dry, stepsPerUnit);

            sample = (dry * (1.0f - wet) + held[channel] * wet) * outGain;
        }
    }
}

} // namespace carve::kernels::bitcrusher
