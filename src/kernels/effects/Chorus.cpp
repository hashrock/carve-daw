#include "Chorus.h"

namespace carve::kernels::effects
{

namespace
{
    // The delay the sweep moves around: long enough that the copy is heard
    // as a second voice rather than as a filter, short enough not to be an
    // echo.
    constexpr double centreMs = 12.0;
    constexpr float maxDepthMs = 10.0f;

    float cubic (const std::vector<float>& line, int size, double readAt) noexcept
    {
        const auto whole = (int) std::floor (readAt);
        const auto t = (float) (readAt - whole);
        auto at = [&] (int i) { return line[(size_t) ((whole + i + size) % size)]; };

        // Catmull-Rom through the four samples around the read position.
        const auto y0 = at (-1), y1 = at (0), y2 = at (1), y3 = at (2);
        return y1 + 0.5f * t * (y2 - y0 + t * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3 + t * (3.0f * (y1 - y2) + y3 - y0)));
    }
} // namespace

// The properties and defaults of tracktion's chorus, which songs hold; the
// ranges are ours (tracktion's had no parameters to range).
const std::array<ParameterInfo, 4> Chorus::parameters {{
    { "depth", "depthMs", NEEDS_TRANS ("Depth"), 0.0f, maxDepthMs, 0.0f, 0.6f, 3.0f,
      [] (float v)               { return juce::String (v, 1) + " ms"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "speed", "speedHz", NEEDS_TRANS ("Speed"), 0.05f, 5.0f, 0.0f, 0.4f, 1.0f,
      [] (float v)               { return juce::String (v, 2) + " Hz"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "width", "width", NEEDS_TRANS ("Width"), 0.0f, 1.0f, 0.0f, 1.0f, 0.5f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },

    { "mix", "mixProportion", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 0.5f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
}};

namespace
{
    using namespace layout;

    // The sweep, then how wide and how much of it.
    constexpr Item chorusItems[] {
        section ("Chorus", 0, true),
            knob (Chorus::depthMs, "Depth", Size::large), knob (Chorus::speedHz, "Speed", Size::large),
        section ("Output", 0, true),
            knob (Chorus::width, "Width", Size::medium), knob (Chorus::mix, "Mix", Size::medium),
    };
} // namespace

const layout::EditorLayout Chorus::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "chorus", .parameters = parameters, .items = chorusItems
};

void Chorus::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    const auto size = (size_t) std::ceil ((centreMs + maxDepthMs) * 0.001 * sampleRate) + 4;

    for (auto& line : lines)
        line.assign (size, 0.0f);
}

void Chorus::process (const ProcessBlock& block) noexcept
{
    const auto size = (int) lines[0].size();
    const auto msToSamples = 0.001 * sampleRate;
    const auto sweep = 0.5 * juce::jlimit (0.0f, maxDepthMs, block.parameters[depthMs]) * msToSamples;
    const auto centre = centreMs * msToSamples;
    const auto increment = juce::jmax (0.0f, block.parameters[speedHz]) / sampleRate;
    const auto offset = 0.5 * juce::jlimit (0.0f, 1.0f, block.parameters[width]);

    // Equal power: half and half is not a dip in level.
    const auto amount = juce::jlimit (0.0f, 1.0f, block.parameters[mix]);
    const auto dryGain = std::cos (amount * juce::MathConstants<float>::halfPi);
    const auto wetGain = std::sin (amount * juce::MathConstants<float>::halfPi);

    const auto numChannels = juce::jmin (2, block.numChannels);

    for (int i = 0; i < block.numSamples; ++i)
    {
        for (int channel = 0; channel < numChannels; ++channel)
        {
            auto& sample = block.channels[channel][i];
            auto& line = lines[channel];
            line[(size_t) writeAt] = sample;

            const auto lfo = std::sin (juce::MathConstants<double>::twoPi * (phase + (channel == 1 ? offset : 0.0)));
            const auto delay = centre + sweep * lfo;
            const auto wet = cubic (line, size, writeAt - delay);

            sample = sample * dryGain + wet * wetGain;
        }

        writeAt = (writeAt + 1) % size;
        phase += increment;
        phase -= std::floor (phase);
    }
}

} // namespace carve::kernels::effects
