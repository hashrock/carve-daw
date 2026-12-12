#include "Reverb.h"

namespace carve::kernels::effects
{

namespace
{
    // Mutually prime-ish lengths, so the lines' echoes do not pile up on the
    // same instants and ring.
    constexpr double lineMs[] { 29.7, 37.1, 41.1, 43.7, 53.0, 59.9, 67.7, 73.1 };
    constexpr double diffuserMs[] { 4.77, 3.59, 12.73, 9.30 };
    constexpr float diffusion = 0.65f;

    // Which way each line is added into each side: half up, half down, a
    // different half for each side, so the two sides are uncorrelated.
    constexpr float leftSigns[] { 1, -1, 1, -1, 1, -1, 1, -1 };
    constexpr float rightSigns[] { 1, 1, -1, -1, 1, 1, -1, -1 };

    // The stored wet and dry values are scaled as tracktion's were.
    constexpr float wetScale = 3.0f, dryScale = 2.0f;

    // Brings the network's output to about the level of what went in.
    constexpr float outputTrim = 0.2f;

    double decaySeconds (float room) noexcept  { return 0.25 * std::pow (40.0, (double) juce::jlimit (0.0f, 1.0f, room)); }

    juce::String gainText (float gain)
    {
        return gain <= 0.0f ? juce::String ("-inf dB") : juce::String (20.0f * std::log10 (gain), 1) + " dB";
    }

    juce::String percentText (float v)  { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
} // namespace

const std::array<ParameterInfo, 6> Reverb::parameters {{
    { "room size", "roomSize", NEEDS_TRANS ("Room Size"), 0.0f, 1.0f, 0.0f, 1.0f, 0.3f,
      [] (float v)               { return juce::String (decaySeconds (v), 1) + " s"; },
      [] (const juce::String& s) { return (float) juce::jlimit (0.0, 1.0, std::log (s.getDoubleValue() / 0.25) / std::log (40.0)); } },

    { "damping", "damp", NEEDS_TRANS ("Damping"), 0.0f, 1.0f, 0.0f, 1.0f, 0.5f, percentText, percentValue },

    { "wet level", "wet", NEEDS_TRANS ("Wet Level"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f / wetScale,
      [] (float v)               { return gainText (wetScale * v); },
      [] (const juce::String& s) { return std::pow (10.0f, s.getFloatValue() / 20.0f) / wetScale; } },

    { "dry level", "dry", NEEDS_TRANS ("Dry Level"), 0.0f, 1.0f, 0.0f, 1.0f, 0.5f,
      [] (float v)               { return gainText (dryScale * v); },
      [] (const juce::String& s) { return std::pow (10.0f, s.getFloatValue() / 20.0f) / dryScale; } },

    { "width", "width", NEEDS_TRANS ("Width"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, percentText, percentValue },

    { "mode", "mode", NEEDS_TRANS ("Freeze"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,
      [] (float v)               { return v >= 0.5f ? juce::String (TRANS ("On")) : juce::String (TRANS ("Off")); },
      [] (const juce::String& s) { return s.containsIgnoreCase ("on") ? 1.0f : 0.0f; } },
}};

namespace
{
    using namespace layout;

    // The room, then the levels it comes out at.
    constexpr Item reverbItems[] {
        section ("Room", 0, true),
            toggle (Reverb::freeze, "Freeze"),
            knob (Reverb::roomSize, "Room Size", Size::large), knob (Reverb::damping, "Damping", Size::medium),
        section ("Output", 0, true),
            knob (Reverb::wetLevel, "Wet Level", Size::large), knob (Reverb::dryLevel, "Dry Level", Size::medium),
            knob (Reverb::width, "Width", Size::medium),
    };
} // namespace

const layout::EditorLayout Reverb::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "reverb", .parameters = parameters, .items = reverbItems
};

void Reverb::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;

    for (int k = 0; k < numLines; ++k)
        lines[k].samples.assign ((size_t) juce::jmax (1, juce::roundToInt (lineMs[k] * 0.001 * sampleRate)), 0.0f);

    for (int k = 0; k < numDiffusers; ++k)
        diffusers[k].samples.assign ((size_t) juce::jmax (1, juce::roundToInt (diffuserMs[k] * 0.001 * sampleRate)), 0.0f);
}

void Reverb::process (const ProcessBlock& block) noexcept
{
    if (block.numChannels < 1)
        return;

    const auto frozen = block.parameters[freeze] >= 0.5f;
    const auto rt60 = decaySeconds (block.parameters[roomSize]);

    float gains[numLines];
    for (int k = 0; k < numLines; ++k)
        gains[k] = frozen ? 1.0f
                          : (float) std::pow (10.0, -3.0 * (double) lines[k].samples.size() / (rt60 * sampleRate));

    const auto damp = juce::jlimit (0.0f, 1.0f, block.parameters[damping]);
    const auto cutoffHz = juce::jmin (0.45 * sampleRate, 18000.0 * std::pow (1500.0 / 18000.0, (double) damp));
    const auto smoothing = frozen ? 1.0f : (float) (1.0 - std::exp (-juce::MathConstants<double>::twoPi * cutoffHz / sampleRate));

    const auto wet = wetScale * juce::jlimit (0.0f, 1.0f, block.parameters[wetLevel]) * outputTrim;
    const auto dry = dryScale * juce::jlimit (0.0f, 1.0f, block.parameters[dryLevel]);
    const auto w = juce::jlimit (0.0f, 1.0f, block.parameters[width]);
    const auto toSame = wet * (0.5f + 0.5f * w), toOther = wet * (0.5f - 0.5f * w);

    auto* left = block.channels[0];
    auto* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    for (int i = 0; i < block.numSamples; ++i)
    {
        const auto inL = left[i];
        const auto inR = right != nullptr ? right[i] : inL;
        auto x = frozen ? 0.0f : 0.5f * (inL + inR);

        for (auto& d : diffusers)
        {
            const auto delayed = d.read();
            const auto v = x + diffusion * delayed;
            d.write (v);
            x = delayed - diffusion * v;
        }

        float outs[numLines];
        float sum = 0.0f, wetL = 0.0f, wetR = 0.0f;

        for (int k = 0; k < numLines; ++k)
        {
            const auto o = lines[k].read();
            wetL += leftSigns[k] * o;
            wetR += rightSigns[k] * o;

            lowpass[k] += smoothing * (o - lowpass[k]);
            outs[k] = lowpass[k];
            sum += outs[k];
        }

        // Householder: each line gets itself less a share of all of them.
        const auto share = sum * (2.0f / numLines);

        for (int k = 0; k < numLines; ++k)
            lines[k].write ((outs[k] - share) * gains[k] + x);

        left[i] = inL * dry + wetL * toSame + wetR * toOther;
        if (right != nullptr)
            right[i] = inR * dry + wetR * toSame + wetL * toOther;
    }
}

} // namespace carve::kernels::effects
