#include "Reverb.h"

namespace carve::kernels::effects
{

namespace
{
    // The stored wet and dry values are scaled as tracktion's were.
    constexpr float wetScale = 3.0f, dryScale = 2.0f;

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

} // namespace carve::kernels::effects
