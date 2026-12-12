#include "Distortion.h"

namespace carve::kernels::distortion
{

namespace
{
    // tanh soft clip. Normalised by the drive gain so turning drive up gets
    // dirtier rather than just louder, which is what makes the mix control
    // usable as a blend rather than a volume.
    float softClip (float x, float driveGain) noexcept
    {
        return std::tanh (x * driveGain) / std::tanh (juce::jmax (1.0f, driveGain));
    }

    juce::String percentText (float v)          { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 4> Distortion::parameters {{
    { "drive", "driveDb", NEEDS_TRANS ("Drive"), 0.0f, 48.0f, 0.0f, 1.0f, 12.0f,
      [] (float v)               { return juce::String (juce::roundToInt (v)) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
    { "tone", "tone", NEEDS_TRANS ("Tone"), 0.0f, 1.0f, 0.0f, 1.0f, 0.7f, percentText, percentValue },
    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, percentText, percentValue },
    { "output", "outputDb", NEEDS_TRANS ("Output"), -24.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v)               { return juce::String (v, 1) + " dB"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },
}};

namespace
{
    using namespace layout;

    // The shaper's curve first: what Drive does is a shape.
    constexpr Item distortionItems[] {
        graph ("curve", GraphAxes::amplitude, -1.0f, 1.0f),
        section ("Drive", 0, true),
            knob (Distortion::driveDb, "Drive", Size::large), knob (Distortion::tone, "Tone", Size::medium),
        section ("Output", 0, true),
            knob (Distortion::mix, "Mix", Size::medium), knob (Distortion::outputDb, "Output", Size::medium),
    };
} // namespace

const layout::EditorLayout Distortion::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "distortion", .parameters = parameters, .items = distortionItems
};

void Distortion::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

void Distortion::process (const ProcessBlock& block) noexcept
{
    const auto driveGain = dbToGain (block.parameters[driveDb]);
    const auto toneAmount = block.parameters[tone];
    const auto wet = block.parameters[mix];
    const auto outGain = dbToGain (block.parameters[outputDb]);

    // Tone runs the low pass from roughly 800Hz (dark) up to past the top of
    // the band (off), so the control reads as "more tone" turning right.
    const auto cutoff = 800.0 * std::pow (25.0, (double) toneAmount);
    const auto coefficient = (float) juce::jlimit (0.0, 1.0,
                                                   1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi
                                                                        * cutoff / sampleRate));

    const auto numChannels = juce::jmin (2, block.numChannels);

    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto* samples = block.channels[channel];
        auto& filter = toneFilter[channel];
        filter.a = coefficient;

        for (int i = 0; i < block.numSamples; ++i)
        {
            const auto dry = samples[i];
            const auto distorted = filter.process (softClip (dry, driveGain));

            samples[i] = (dry * (1.0f - wet) + distorted * wet) * outGain;
        }
    }
}

} // namespace carve::kernels::distortion
