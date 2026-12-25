#include "BassModelKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

namespace
{
    const bassmodel::Options d;

    const juce::StringArray styleNames { "Fingers", "Pick", "Thumb", "Pop", "Slap & Pop" };
    const juce::StringArray legatoNames { "Retrigger", "Hammer-on", "Slide" };

    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
    juce::String times (float v)                { return juce::String::charToString (0x00d7) + juce::String (v, 2); }
    float plain (const juce::String& s)         { return s.retainCharacters ("0123456789.-").getFloatValue(); }

    juce::String choiceText (const juce::StringArray& names, float v)
    {
        return names[juce::jlimit (0, juce::jmax (0, names.size() - 1), juce::roundToInt (v))];
    }

    float choiceValue (const juce::StringArray& names, const juce::String& s)
    {
        const int i = names.indexOf (s.trim(), true);
        return (float) (i >= 0 ? i : juce::jlimit (0, juce::jmax (0, names.size() - 1), s.getIntValue()));
    }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 15> BassModelKernel::parameters {{
    { "style", "style", "Playing Style", 0.0f, 4.0f, 1.0f, 1.0f, (float) d.style,
      [] (float v) { return choiceText (styleNames, v); }, [] (const juce::String& s) { return choiceValue (styleNames, s); } },
    { "pluck", "pluck", "Pluck Position", 0.06f, 0.45f, 0.0f, 1.0f, (float) d.pluck,
      [] (float v) { return juce::String (juce::roundToInt (v * bassmodel::scaleLength * 100.0)) + " cm"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() / (float) (bassmodel::scaleLength * 100.0); } },
    { "pickup", "pickup", "Pickup Blend", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.pickup,
      [] (float v) { return v < 0.02f ? juce::String ("neck") : v > 0.98f ? juce::String ("bridge")
                                                    : juce::String (juce::roundToInt (v * 100.0f)) + "% bridge"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() * 0.01f; } },
    { "height", "height", "Pickup Height", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.height, percent, percentValue },
    { "tone", "tone", "Tone", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.tone, percent, percentValue },
    { "action", "action", "Action", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.action, percent, percentValue },
    { "sustain", "sustain", "Sustain", 0.2f, 2.0f, 0.0f, 1.0f, (float) d.sustain, times, plain },
    { "bright", "bright", "String Age", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.bright,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% new"; }, percentValue },
    { "mute", "mute", "Palm Mute", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.mute, percent, percentValue },
    { "slide", "slide", "Slide Time", 0.02f, 0.4f, 0.0f, 1.0f, (float) d.slide,
      [] (float v) { return juce::String (juce::roundToInt (v * 1000.0f)) + " ms"; },
      [] (const juce::String& s) { return s.retainCharacters ("0123456789.").getFloatValue() * 0.001f; } },
    { "fretless", "fretless", "Fretless Slides", 0.0f, 1.0f, 1.0f, 1.0f, (float) d.fretless,
      [] (float v) { return v >= 0.5f ? juce::String ("on") : juce::String ("off"); },
      [] (const juce::String& s) { return s.trim().equalsIgnoreCase ("on") || s.getFloatValue() >= 0.5f ? 1.0f : 0.0f; } },
    { "legato", "legato", "Legato", 0.0f, 2.0f, 1.0f, 1.0f, (float) d.legato,
      [] (float v) { return choiceText (legatoNames, v); }, [] (const juce::String& s) { return choiceValue (legatoNames, s); } },
    { "drive", "drive", "Drive", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.drive, percent, percentValue },
    { "amp", "amp", "DI / Amp", 0.0f, 1.0f, 0.0f, 1.0f, (float) d.amp, percent, percentValue },
    { "volume", "volume", "Volume", 0.0f, 1.5f, 0.0f, 1.0f, (float) d.volume,
      [] (float v) { return v <= 0.0f ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (v / 0.8f), 1) + " dB"; },
      [] (const juce::String& s) { return 0.8f * juce::Decibels::decibelsToGain (s.getFloatValue()); } },
}};

namespace
{
    using namespace kernels::layout;
    using K = BassModelKernel;

    // Grouped by where in the instrument each acts, as on the instrument:
    // the hand that plays, the hand that frets, the strings themselves, then
    // what turns their motion into sound (the pickups) and what shapes it
    // after (the amp). The menus are the playing style and what a note
    // played over a held one does.
    constexpr Item bassModelItems[] {
        section ("Right Hand"),
            choice (K::style, "Fingers|Pick|Thumb|Pop|Slap & Pop", "", NEEDS_TRANS ("Playing style")),
            knob (K::pluck, "Position", Size::large),

        section ("Fretting Hand"),
            choice (K::legato, "Retrigger|Hammer-on|Slide", "", NEEDS_TRANS ("What a note played over a held one does")),
            toggle (K::fretless, "Fretless"),
            knob (K::slide, "Slide", Size::medium),

        section ("Strings"),
            knob (K::action, "Action", Size::medium),
            knob (K::sustain, "Sustain", Size::medium),
            knob (K::bright, "Age", Size::medium),
            knob (K::mute, "Mute", Size::medium),

        pageRow(),
        section ("Pickups"),
            knob (K::pickup, "Neck/Bridge", Size::large),
            knob (K::height, "Height", Size::medium),
            knob (K::tone, "Tone", Size::medium),

        section ("Amp"),
            knob (K::amp, "DI/Amp", Size::medium),
            knob (K::drive, "Drive", Size::medium),
            knob (K::volume, "Volume", Size::large),
    };
} // namespace

const kernels::layout::EditorLayout BassModelKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "bass-model", .parameters = parameters, .items = bassModelItems
};

} // namespace carve::plugins
