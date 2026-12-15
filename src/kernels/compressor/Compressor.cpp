#include "Compressor.h"

namespace carve::kernels::compressor
{

namespace
{
    // Around the threshold the ratio comes in over this many dB rather than
    // at once.
    constexpr float kneeDb = 4.0f;

    // Below this the detector hears silence.
    constexpr float floorPower = 1.0e-12f;

    float coefficient (float ms, double sampleRate) noexcept
    {
        return (float) std::exp (-1.0 / (juce::jmax (0.01, (double) ms) * 0.001 * sampleRate));
    }

    juce::String dbText (float db)  { return juce::String (db, 1) + " dB"; }

    float dbValue (const juce::String& s)  { return s.getFloatValue(); }
} // namespace

const std::array<ParameterInfo, 6> Compressor::parameters {{
    { "threshold", "threshold", NEEDS_TRANS ("Threshold"), 0.01f, 1.0f, 0.0f, 0.3f, 0.501187f,
      [] (float v)               { return dbText (gainToDb (v)); },
      [] (const juce::String& s) { return juce::jlimit (0.01f, 1.0f, dbToGain (s.getFloatValue())); } },

    { "ratio", "ratio", NEEDS_TRANS ("Ratio"), 0.0f, 0.95f, 0.0f, 1.0f, 0.5f,
      [] (float v)               { return (v > 0.001f ? juce::String (1.0f / v, 2) : juce::String ("INF")) + " : 1"; },
      [] (const juce::String& s)
      {
          const auto r = s.getFloatValue();
          return s.containsIgnoreCase ("inf") || r <= 0.0f ? 0.0f : juce::jlimit (0.0f, 0.95f, 1.0f / juce::jmax (1.0f, r));
      },
      true },   // an inverse: turned up is a higher ratio

    { "attack", "attack", NEEDS_TRANS ("Attack"), 0.3f, 200.0f, 0.0f, 0.4f, 100.0f,
      [] (float v)               { return juce::String (v, 1) + " ms"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "release", "release", NEEDS_TRANS ("Release"), 10.0f, 300.0f, 0.0f, 0.5f, 100.0f,
      [] (float v)               { return juce::String (v, 1) + " ms"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "output gain", "outputDb", NEEDS_TRANS ("Output gain"), -10.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, dbValue },

    { "input gain", "inputDb", NEEDS_TRANS ("Sidechain gain"), -24.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, dbValue },
}};

namespace
{
    using namespace layout;

    // The curve the four controls draw, then them, then the levels around.
    constexpr Item compressorItems[] {
        graph ("transfer", GraphAxes::level, -48.0f, 12.0f),
        pageRow(),
        section ("Compression", 0, true),
            knob (Compressor::threshold, "Threshold", Size::large), knob (Compressor::ratio, "Ratio", Size::large),
            knob (Compressor::attack, "Attack", Size::medium), knob (Compressor::release, "Release", Size::medium),
        section ("Levels", 0, true),
            knob (Compressor::outputGain, "Output", Size::medium), knob (Compressor::detectorGain, "Sidechain", Size::medium),
    };
} // namespace

const layout::EditorLayout Compressor::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "compressor", .parameters = parameters, .items = compressorItems
};

void Compressor::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    shared.reductionDb.store (0.0f, std::memory_order_relaxed);
}

void Compressor::process (const ProcessBlock& block) noexcept
{
    const auto numAudio = juce::jmin (2, block.numChannels);
    if (numAudio < 1)
        return;

    const auto* trigger = shared.useSidechain.load (std::memory_order_relaxed) && block.numChannels > 2
                              ? block.channels[2] : nullptr;

    const auto thresholdDb = gainToDb (juce::jlimit (0.01f, 1.0f, block.parameters[threshold]));
    const auto slope = 1.0f - juce::jlimit (0.0f, 0.95f, block.parameters[ratio]);   // dB off per dB over
    const auto rise = coefficient (block.parameters[attack], sampleRate);
    const auto fall = coefficient (block.parameters[release], sampleRate);
    const auto makeup = dbToGain (block.parameters[outputGain]);
    const auto detectorPower = juce::square (dbToGain (block.parameters[detectorGain]));

    float most = 0.0f;

    for (int i = 0; i < block.numSamples; ++i)
    {
        float power = 0.0f;

        if (trigger != nullptr)
        {
            power = trigger[i] * trigger[i];
        }
        else
        {
            for (int channel = 0; channel < numAudio; ++channel)
                power = juce::jmax (power, block.channels[channel][i] * block.channels[channel][i]);
        }

        power *= detectorPower;
        const auto k = power > meanSquare ? rise : fall;
        meanSquare = power + k * (meanSquare - power);

        // The gain computer, with the knee: none below it, the full slope
        // above it, a parabola joining the two across it.
        const auto over = 10.0f * std::log10 (juce::jmax (floorPower, meanSquare)) - thresholdDb;
        float reduction = 0.0f;

        if (over >= 0.5f * kneeDb)
            reduction = slope * over;
        else if (over > -0.5f * kneeDb)
            reduction = slope * juce::square (over + 0.5f * kneeDb) / (2.0f * kneeDb);

        most = juce::jmax (most, reduction);
        const auto gain = dbToGain (-reduction) * makeup;

        for (int channel = 0; channel < numAudio; ++channel)
            block.channels[channel][i] *= gain;
    }

    shared.reductionDb.store (-most, std::memory_order_relaxed);
}

} // namespace carve::kernels::compressor
