#include "PianoKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    juce::String times (float v)                { return juce::String::charToString (0x00d7) + juce::String (v, 2); }
    float plain (const juce::String& s)         { return s.retainCharacters ("0123456789.-").getFloatValue(); }
    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 9> PianoKernel::parameters {{
    // Hardness is stored as an exponent: the felt's stiffness is 4^v times
    // the modelled one, so the knob's centre is the instrument as designed.
    { "hardness", "hardness", "Hammer Hardness", -2.0f, 2.0f, 0.0f, 1.0f, 0.0f,
      [] (float v) { return juce::String::charToString (0x00d7) + juce::String (std::pow (4.0f, v), 2); },
      [] (const juce::String& s)
      {
          const auto factor = s.retainCharacters ("0123456789.").getFloatValue();
          return factor > 0.0f ? std::log (factor) / std::log (4.0f) : 0.0f;
      } },
    { "knock", "knock", "Knock", 0.0f, 4.0f, 0.0f, 1.0f, 1.0f, times, plain },
    { "detune", "detune", "Unison Detune", 0.0f, 5.0f, 0.0f, 1.0f, 1.0f, times, plain },
    { "sympathetic", "sympathetic", "String Resonance", 0.0f, 3.0f, 0.0f, 1.0f, 1.0f, times, plain },
    { "brightness", "brightness", "Brightness", 0.0f, 2.0f, 0.0f, 1.0f, 0.6f, percent, percentValue },
    { "board", "board", "Soundboard", 0.0f, 2.0f, 0.0f, 1.0f, 1.0f, times, plain },
    { "reverb", "reverb", "Room", 0.0f, 0.6f, 0.0f, 1.0f, 0.18f, percent, percentValue },
    { "volume", "volume", "Volume", 0.0f, 1.5f, 0.0f, 1.0f, 0.8f,
      [] (float v) { return v <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (v / 0.8f), 1) + " dB"; },
      [] (const juce::String& s) { return 0.8f * juce::Decibels::decibelsToGain (s.getFloatValue()); } },
    { "pedal", "pedal", "Sustain Pedal", 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,
      [] (float v) { return v >= 0.5f ? juce::String ("down") : juce::String ("up"); },
      [] (const juce::String& s) { return s.trim().equalsIgnoreCase ("down") || s.getFloatValue() >= 0.5f ? 1.0f : 0.0f; } },
}};

namespace
{
    using namespace kernels::layout;
    using P = PianoKernel;

    // Where in the instrument each knob acts: the hammer, the strings, the
    // case, the room. The pedal is a parameter (MIDI keyboards here send
    // notes only), so it is a switch in the strings' title band; the app's
    // keyboard has it too.
    constexpr Item pianoItems[] {
        section ("Hammer"),
            knob (P::hardness, "Hardness", Size::large),
            knob (P::knock, "Knock", Size::medium),

        section ("Strings"),
            toggle (P::pedal, "Pedal"),
            knob (P::detune, "Detune", Size::medium),
            knob (P::sympathetic, "Resonance", Size::medium),

        section ("Body"),
            knob (P::brightness, "Bright", Size::medium),
            knob (P::board, "Board", Size::medium),

        section ("Room"),
            knob (P::reverb, "Room", Size::medium),
            knob (P::volume, "Volume", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout PianoKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "piano", .parameters = parameters, .items = pianoItems
};

} // namespace carve::plugins
