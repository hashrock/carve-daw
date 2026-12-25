#include "DrumSynthKernel.h"

#include <algorithm>

namespace carve::plugins
{

namespace
{
    juce::String percentText (float v)   { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }

    juce::String secondsText (float v)
    {
        return v < 1.0f ? juce::String (juce::roundToInt (v * 1000.0f)) + " ms"
                        : juce::String (v, 2) + " s";
    }

    float secondsValue (const juce::String& s)
    {
        const auto v = s.getFloatValue();
        return s.containsIgnoreCase ("ms") ? v * 0.001f : v;
    }
    juce::String hzText (float v)                 { return juce::String (juce::roundToInt (v)) + " Hz"; }
    float plainValue (const juce::String& s)       { return s.getFloatValue(); }
    juce::String dbText (float v)                 { return juce::String (v, 1) + " dB"; }
} // namespace

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 19> DrumSynthKernel::parameters {{
    { "kickTune", "kickTune", "Kick Tune", 30.0f, 90.0f, 0.0f, 1.0f, 50.0f, hzText, plainValue },
    { "kickDecay", "kickDecay", "Kick Decay", 0.1f, 2.0f, 0.0f, 0.5f, 0.5f, secondsText, secondsValue },
    { "kickSweep", "kickSweep", "Kick Sweep", 0.0f, 1.0f, 0.0f, 1.0f, 0.5f, percentText, percentValue },
    { "kickDrive", "kickDrive", "Kick Drive", 0.0f, 1.0f, 0.0f, 1.0f, 0.2f, percentText, percentValue },
    { "kickClick", "kickClick", "Kick Click", 0.0f, 1.0f, 0.0f, 1.0f, 0.25f, percentText, percentValue },
    { "snareSnappy", "snareSnappy", "Snare Snappy", 0.0f, 1.0f, 0.0f, 1.0f, 0.6f, percentText, percentValue },
    { "snareDecay", "snareDecay", "Snare Decay", 0.05f, 0.6f, 0.0f, 0.6f, 0.05f, secondsText, secondsValue },
    // From 0.05 once: the knob's middle is where it was.
    { "clapDecay", "clapDecay", "Clap Decay", 0.01f, 0.8f, 0.0f, kernels::skewForCentre (0.01f, 0.8f, 0.286f), 0.05f,
      secondsText, secondsValue, false, 0.05f },
    { "closedHatDecay", "closedHatDecay", "Closed Hat Decay", 0.02f, 0.3f, 0.0f, 0.5f, 0.06f, secondsText, secondsValue },
    { "openHatDecay", "openHatDecay", "Open Hat Decay", 0.1f, 1.5f, 0.0f, 0.5f, 0.5f, secondsText, secondsValue },
    { "tomDecay", "tomDecay", "Tom Decay", 0.1f, 1.0f, 0.0f, 0.6f, 0.35f, secondsText, secondsValue },
    { "kickLevel", "kickLevel", "Kick Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "rimLevel", "rimLevel", "Rim Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "snareLevel", "snareLevel", "Snare Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "clapLevel", "clapLevel", "Clap Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "closedHatLevel", "closedHatLevel", "Closed Hat Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "openHatLevel", "openHatLevel", "Open Hat Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "tomLevel", "tomLevel", "Tom Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
    { "cowbellLevel", "cowbellLevel", "Cowbell Level", -24.0f, 6.0f, 0.0f, 1.0f, 0.0f, dbText, plainValue },
}};

namespace
{
    using namespace kernels::layout;
    using D = DrumSynthKernel;

    constexpr Item drumPad (const char* name, D::Drum drum)
    {
        return pad (name, D::getNoteForDrum (drum), (int) drum);
    }

    // Short names on the pads -- "Low Tom" does not fit a pad -- with the
    // note under each, so the pads double as the key map for drawing a
    // pattern. The kick, the one drum with a sound of its own to shape, is
    // two columns wide.
    constexpr Item drumSynthItems[] {
        section ("", 2, true), drumPad ("Kick", D::Drum::kick),
            knob (D::kickLevel, "Level", Size::large), row(),
            knob (D::kickTune, "Tune", Size::medium), knob (D::kickDecay, "Decay", Size::medium), row(),
            knob (D::kickSweep, "Sweep", Size::small), knob (D::kickDrive, "Drive", Size::small),
            knob (D::kickClick, "Click", Size::small),
        section ("", 1, true), drumPad ("Rim", D::Drum::rim),
            knob (D::rimLevel, "Level", Size::large),
        section ("", 1, true), drumPad ("Snare", D::Drum::snare),
            knob (D::snareLevel, "Level", Size::large), row(),
            knob (D::snareSnappy, "Snappy", Size::small), row(),
            knob (D::snareDecay, "Decay", Size::small),
        section ("", 1, true), drumPad ("Clap", D::Drum::clap),
            knob (D::clapLevel, "Level", Size::large), row(),
            knob (D::clapDecay, "Decay", Size::medium),
        section ("", 1, true), drumPad ("CH", D::Drum::closedHat),
            knob (D::closedHatLevel, "Level", Size::large), row(),
            knob (D::closedHatDecay, "Decay", Size::medium),
        section ("", 1, true), drumPad ("OH", D::Drum::openHat),
            knob (D::openHatLevel, "Level", Size::large), row(),
            knob (D::openHatDecay, "Decay", Size::medium),
        section ("", 2, true), drumPad ("LT", D::Drum::lowTom), drumPad ("MT", D::Drum::midTom),
            drumPad ("HT", D::Drum::highTom),
            knob (D::tomLevel, "Level", Size::large), row(),
            knob (D::tomDecay, "Decay", Size::medium),
        section ("", 1, true), drumPad ("Bell", D::Drum::cowbell),
            knob (D::cowbellLevel, "Level", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout DrumSynthKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "drum-synth", .parameters = parameters, .items = drumSynthItems
};

//==============================================================================
const char* DrumSynthKernel::getDrumName (Drum drum)
{
    switch (drum)
    {
        case Drum::kick:      return "Kick";
        case Drum::rim:       return "Rim";
        case Drum::snare:     return "Snare";
        case Drum::clap:      return "Clap";
        case Drum::closedHat: return "CH";
        case Drum::openHat:   return "OH";
        case Drum::lowTom:    return "Low Tom";
        case Drum::midTom:    return "Mid Tom";
        case Drum::highTom:   return "High Tom";
        case Drum::cowbell:   return "Cowbell";
    }

    return "";
}

} // namespace carve::plugins
