#include "Chorus.h"

namespace carve::kernels::effects
{

namespace
{
    constexpr float maxDepthMs = 10.0f;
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

} // namespace carve::kernels::effects
