#include "Phaser.h"

namespace carve::kernels::effects
{

namespace
{
    constexpr float maxDepth = 7.0f;       // octaves: 200 Hz to 25.6 kHz, capped below Nyquist
    constexpr float maxFeedback = 0.9f;    // past this the notches ring on their own
} // namespace

// The properties and defaults of tracktion's phaser, which songs hold; the
// ranges are ours (tracktion's had no parameters to range).
const std::array<ParameterInfo, 3> Phaser::parameters {{
    { "depth", "depth", NEEDS_TRANS ("Depth"), 0.0f, maxDepth, 0.0f, 1.0f, 5.0f,
      [] (float v)               { return juce::String (v, 1) + " oct"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "rate", "rate", NEEDS_TRANS ("Rate"), 0.02f, 5.0f, 0.0f, 0.4f, 0.4f,
      [] (float v)               { return juce::String (v, 2) + " Hz"; },
      [] (const juce::String& s) { return s.getFloatValue(); } },

    { "feedback", "feedback", NEEDS_TRANS ("Feedback"), 0.0f, maxFeedback, 0.0f, 1.0f, 0.7f,
      [] (float v)               { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
}};

namespace
{
    using namespace layout;

    // The sweep, then how sharp its notches are.
    constexpr Item phaserItems[] {
        section ("Sweep", 0, true),
            knob (Phaser::depth, "Depth", Size::large), knob (Phaser::rate, "Rate", Size::large),
        section ("Resonance", 0, true),
            knob (Phaser::feedback, "Feedback", Size::large),
    };
} // namespace

const layout::EditorLayout Phaser::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "phaser", .parameters = parameters, .items = phaserItems
};

} // namespace carve::kernels::effects
