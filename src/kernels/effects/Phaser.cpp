#include "Phaser.h"

namespace carve::kernels::effects
{

namespace
{
    constexpr double lowestHz = 200.0;
    constexpr float maxDepth = 7.0f;       // octaves: 200 Hz to 25.6 kHz, capped below Nyquist
    constexpr float maxFeedback = 0.9f;    // past this the notches ring on their own
} // namespace

// The properties and defaults of tracktion's phaser, which songs hold; the
// ranges are ours (tracktion's had no parameters to range).
const std::array<ParameterInfo, 3> Phaser::parameters {{
    { "depth", "depth", NEEDS_TRANS ("Depth"), 0.0f, maxDepth, 0.0f, 1.0f, 5.0f,
      [] (float v)               { return juce::String (v, 1) + " oct"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "rate", "rate", NEEDS_TRANS ("Rate"), 0.02f, 5.0f, 0.0f, 0.4f, 0.4f,
      [] (float v)               { return juce::String (v, 2) + " Hz"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "feedback", "feedback", NEEDS_TRANS ("Feedback"), 0.0f, maxFeedback, 0.0f, 1.0f, 0.7f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
}};

namespace
{
    using namespace layout;

    // The sweep, then how sharp its notches are.
    constexpr Item phaserItems[] {
        section ("Sweep", 0, true),
            knob (Phaser::depth, "Depth", Size::large), knob (Phaser::rate, "Rate", Size::large),
        section ("Resonance", 0, true),
            knob (Phaser::feedback, "Feedback", Size::large),
    };
} // namespace

const layout::EditorLayout Phaser::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "phaser", .parameters = parameters, .items = phaserItems
};

void Phaser::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void Phaser::process (const ProcessBlock& block) noexcept
{
    const auto octaves = (double) juce::jlimit (0.0f, maxDepth, block.parameters[depth]);
    const auto increment = juce::jmax (0.0f, block.parameters[rate]) / sampleRate;
    const auto fb = juce::jlimit (0.0f, maxFeedback, block.parameters[feedback]);
    const auto ceilingHz = 0.45 * sampleRate;
    const auto numChannels = juce::jmin (2, block.numChannels);

    for (int i = 0; i < block.numSamples; ++i)
    {
        for (int channel = 0; channel < numChannels; ++channel)
        {
            // From 0 to 1 and back, as a sine; exponential in frequency, so
            // the notches move as evenly through the octaves as they sound.
            const auto lfo = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (phase + (channel == 1 ? 0.25 : 0.0)));
            const auto hz = juce::jmin (ceilingHz, lowestHz * std::exp2 (octaves * lfo));

            // A first-order all-pass at hz: a = (tan - 1) / (tan + 1).
            const auto t = std::tan (juce::MathConstants<double>::pi * hz / sampleRate);
            const auto a = (float) ((t - 1.0) / (t + 1.0));

            auto& sample = block.channels[channel][i];
            auto x = sample + fb * last[channel];

            for (auto& s : state[channel])
            {
                // Transposed direct form: y = a x + s; s = x - a y.
                const auto y = a * x + s;
                s = x - a * y;
                x = y;
            }

            last[channel] = x;
            sample = 0.5f * (sample + x);
        }

        phase += increment;
        phase -= std::floor (phase);
    }
}

} // namespace carve::kernels::effects
