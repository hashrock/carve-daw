#include "BusCompressor.h"

namespace carve::kernels::buscompressor
{

namespace
{
    float plain (const juce::String& s)  { return s.getFloatValue(); }
    juce::String db (float v)            { return juce::String (v, 1) + " dB"; }

    juce::String ms (float v)
    {
        return v < 10.0f ? juce::String (v, 1) + " ms" : juce::String (juce::roundToInt (v)) + " ms";
    }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
const std::array<ParameterInfo, 6> BusCompressor::parameters {{
    { "threshold", "threshold", NEEDS_TRANS ("Threshold"), -40.0f, 0.0f, 0.0f, 1.0f, -18.0f, db, plain },
    { "ratio", "ratio", NEEDS_TRANS ("Ratio"), 1.0f, 20.0f, 0.0f, skewForCentre (1.0f, 20.0f, 4.0f), 4.0f,
      [] (float v) { return juce::String (v, v < 10.0f ? 1 : 0) + ":1"; }, plain },
    { "attack", "attack", NEEDS_TRANS ("Attack"), 0.1f, 100.0f, 0.0f, skewForCentre (0.1f, 100.0f, 10.0f), 10.0f, ms, plain },
    { "release", "release", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, skewForCentre (10.0f, 1000.0f, 120.0f), 120.0f, ms, plain },
    { "makeup", "makeup", NEEDS_TRANS ("Makeup"), 0.0f, 24.0f, 0.0f, 1.0f, 0.0f, db, plain },
    { "mix", "mix", NEEDS_TRANS ("Mix"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% wet"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
}};

namespace
{
    using namespace layout;

    // The curve, then the controls that shape it, then what follows it.
    constexpr Item busCompressorItems[] {
        graph ("transfer", GraphAxes::level, -48.0f, 12.0f),
        pageRow(),
        section ("Compression", 0, true),
            knob (BusCompressor::threshold, "Threshold", Size::large), knob (BusCompressor::ratio, "Ratio", Size::large),
            knob (BusCompressor::attack, "Attack", Size::medium), knob (BusCompressor::release, "Release", Size::medium),
        section ("Output", 0, true),
            knob (BusCompressor::makeup, "Makeup", Size::medium), knob (BusCompressor::mix, "Mix", Size::medium),
    };
} // namespace

const layout::EditorLayout BusCompressor::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "bus-compressor", .parameters = parameters, .items = busCompressorItems
};

fx::BusCompressor::Settings BusCompressor::settingsFor (std::span<const float> p) noexcept
{
    fx::BusCompressor::Settings s;
    s.thresholdDb = p[threshold];
    s.ratio = p[ratio];
    s.attackMs = p[attack];
    s.releaseMs = p[release];
    s.makeupDb = p[makeup];
    s.mix = p[mix];
    return s;
}

void BusCompressor::prepare (const ProcessSpec& spec)
{
    compressor.prepare (spec.sampleRate);
}

void BusCompressor::process (const ProcessBlock& block) noexcept
{
    const int numChannels = juce::jmin (2, block.numChannels);

    if (numChannels == 0)
        return;

    compressor.process (block.channels, numChannels, block.numSamples, settingsFor (block.parameters), &shared.history);
    shared.reductionDb.store (compressor.getReductionDb(), std::memory_order_relaxed);
}

} // namespace carve::kernels::buscompressor
