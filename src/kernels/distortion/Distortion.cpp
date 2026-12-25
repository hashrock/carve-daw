#include "Distortion.h"

namespace carve::kernels::distortion
{

namespace
{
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

} // namespace carve::kernels::distortion
