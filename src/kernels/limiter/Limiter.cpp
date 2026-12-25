#include "Limiter.h"

namespace carve::kernels::limiter
{

namespace
{
    juce::String dbText (float v)               { return juce::String (v, 1) + " dB"; }
    float plainValue (const juce::String& s)    { return s.getFloatValue(); }

    juce::String msText (float v)
    {
        return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " ms"
                           : juce::String (v * 0.001f, 2) + " s";
    }

    float msValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("ms") ? v : v * 1000.0f;
    }
} // namespace

// The ids, properties, ranges and defaults are the ones songs already hold.
// A ceiling just under full scale, and a release slow enough not to pump on
// a mix: the settings a safety limiter is left at.
const std::array<ParameterInfo, 3> Limiter::parameters {{
    { "input", "inputDb", NEEDS_TRANS ("Input"), -12.0f, 24.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "ceiling", "ceilingDb", NEEDS_TRANS ("Ceiling"), -12.0f, 0.0f, 0.0f, 1.0f, -0.3f, dbText, plainValue },
    { "release", "releaseMs", NEEDS_TRANS ("Release"), 10.0f, 1000.0f, 0.0f, 0.4f, 150.0f, msText, msValue },
}};

namespace
{
    using namespace layout;

    // In and ceiling are the curve's two corners; the release is how it
    // lets go.
    constexpr Item limiterItems[] {
        graph ("transfer", GraphAxes::level, -36.0f, 6.0f),
        pageRow(),
        section ("", 0, true),
            knob (Limiter::inputDb, "Input", Size::large), knob (Limiter::ceilingDb, "Ceiling", Size::large),
            knob (Limiter::releaseMs, "Release", Size::medium),
    };
} // namespace

const layout::EditorLayout Limiter::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "limiter", .parameters = parameters, .items = limiterItems
};

} // namespace carve::kernels::limiter
