#include "Filter.h"

namespace carve::kernels::effects
{

namespace
{
    constexpr float minHz = 10.0f, maxHz = 22000.0f;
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

} // namespace carve::kernels::effects
