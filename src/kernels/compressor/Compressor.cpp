#include "Compressor.h"

namespace carve::kernels::compressor
{

namespace
{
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

} // namespace carve::kernels::compressor
