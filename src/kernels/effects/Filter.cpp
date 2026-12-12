#include "Filter.h"

namespace carve::kernels::effects
{

namespace
{
    constexpr float minHz = 10.0f, maxHz = 22000.0f;

    // 1/Q for a Butterworth response: no bump at the cutoff.
    constexpr float damping = 1.41421356f;

    // How long the cutoff takes to settle on a new value, roughly.
    constexpr double glideSeconds = 0.01;
} // namespace

// The ids, properties and range of the filter songs already hold; highPass
// takes the place of tracktion's text "mode".
const std::array<ParameterInfo, 2> Filter::parameters {{
    { "frequency", "frequency", NEEDS_TRANS ("Frequency"), minHz, maxHz, 0.0f, 0.25f, 4000.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v)) + " Hz"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "highPass", "highPass", NEEDS_TRANS ("High Pass"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,
      [] (float v)               { return v >= 0.5f ? juce::String (TRANS ("High pass")) : juce::String (TRANS ("Low pass")); },
      [] (const juce::String& s) { return s.containsIgnoreCase ("high") ? 1.0f : 0.0f; } },
}};

namespace
{
    using namespace layout;

    // The response first: what the two controls do is a shape.
    constexpr Item filterItems[] {
        graph ("response", GraphAxes::frequency, -36.0f, 12.0f),
        pageRow(),
        section ("", 0, true),
            choice (Filter::highPass, "Low pass|High pass", "0|1", NEEDS_TRANS ("Which side of the cutoff gets through")),
            knob (Filter::frequency, "Frequency", Size::large),
    };
} // namespace

const layout::EditorLayout Filter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "filter", .parameters = parameters, .items = filterItems
};

void Filter::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    glide = (float) (1.0 - std::exp (-1.0 / (glideSeconds * sampleRate)));
}

void Filter::process (const ProcessBlock& block) noexcept
{
    const auto ceiling = (float) (0.49 * sampleRate);
    const auto target = std::log2 (juce::jlimit (minHz, juce::jmin (maxHz, ceiling), block.parameters[frequency]));
    const auto high = block.parameters[highPass] >= 0.5f;
    const auto numChannels = juce::jmin (2, block.numChannels);

    if (smoothedHz < 0.0f)
        smoothedHz = target;

    // The coefficients, worked out again only while the cutoff is moving.
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float coefficientsFor = -1.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        smoothedHz += glide * (target - smoothedHz);

        if (! juce::exactlyEqual (smoothedHz, coefficientsFor))
        {
            coefficientsFor = smoothedHz;
            const auto g = (float) std::tan (juce::MathConstants<double>::pi * std::exp2 ((double) smoothedHz) / sampleRate);
            a1 = 1.0f / (1.0f + g * (g + damping));
            a2 = g * a1;
            a3 = g * a2;
        }

        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto& sample = block.channels[channel][i];
            auto& s1 = ic1[channel];
            auto& s2 = ic2[channel];

            const auto v3 = sample - s2;
            const auto v1 = a1 * s1 + a2 * v3;
            const auto v2 = s2 + a2 * s1 + a3 * v3;
            s1 = 2.0f * v1 - s1;
            s2 = 2.0f * v2 - s2;

            sample = high ? sample - damping * v1 - v2 : v2;
        }
    }
}

} // namespace carve::kernels::effects
