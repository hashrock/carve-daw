#include "ElectricBassKernel.h"

// The Electric Bass's parameter table and its layout table: plain data, apart
// from the kernel (ElectricBassKernel.cpp) so that what draws them (the UI
// playground's layout stories) need not bring the kit and its decoder.

namespace carve::plugins
{

namespace
{
    juce::String signedText (float v, int decimals, const char* unit)
    {
        return (v > 0.0f ? "+" : "") + juce::String (v, decimals) + unit;
    }
} // namespace

namespace
{
    juce::String percent (float v)              { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }
    float percentValue (const juce::String& s)  { return s.getFloatValue() * 0.01f; }
    float plain (const juce::String& s)         { return s.getFloatValue(); }
    juce::String eqDb (float v)                 { return signedText (v, 1, " dB"); }
}

// In the order the plugin added them before it moved onto this type, with
// the same properties and defaults: songs keep their state.
const std::array<kernels::ParameterInfo, 21> ElectricBassKernel::parameters {{
    { "pick", "pick", "Pluck Position", 0.0f, 0.4f, 0.0f, 1.0f, 0.0f,
      [] (float v) { return v < 0.03f ? juce::String ("as recorded") : juce::String (juce::roundToInt (v * 100.0f)) + "% from bridge"; },
      percentValue },
    { "mute", "mute", "Palm Mute", 0.0f, 1.0f, 0.0f, 1.0f, 0.0f,
      [] (float v) { return v <= 0.0f ? juce::String ("off") : percent (v); }, percentValue },
    { "attack", "attack", "Attack", -30.0f, 12.0f, 0.0f, 1.0f, 0.0f, [] (float v) { return signedText (v, 1, " dB"); }, plain },
    { "attackEq", "attackEq", "Attack Evenness", 0.0f, 1.0f, 0.0f, 1.0f, 0.5f, percent, percentValue },
    { "tone", "tone", "Tone", -6.0f, 6.0f, 0.0f, 1.0f, 0.0f, [] (float v) { return signedText (v, 1, " dB/oct"); }, plain },
    { "body", "body", "Body", -12.0f, 12.0f, 0.0f, 1.0f, 0.0f, [] (float v) { return signedText (v, 1, " dB"); }, plain },
    { "buzz", "buzz", "Fret Buzz", -61.0f, 12.0f, 0.0f, 1.0f, 0.0f,
      [] (float v) { return v <= -60.0f ? juce::String ("off") : signedText (v, 1, " dB"); }, plain },
    { "sustain", "sustain", "Sustain", 0.25f, 3.0f, 0.0f, kernels::skewForCentre (0.25f, 3.0f, 1.0f), 1.0f,
      [] (float v) { return juce::String::charToString (0x00d7) + juce::String (v, 2); }, plain },
    { "slideTime", "slideTime", "Slide Time", 0.03f, 0.6f, 0.0f, 1.0f, 0.12f,
      [] (float v) { return juce::String (juce::roundToInt (v * 1000.0f)) + " ms"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.001f; } },
    { "tap", "tap", "Fret Tap", -40.0f, 0.0f, 0.0f, 1.0f, -14.0f,
      [] (float v) { return v <= -40.0f ? juce::String ("off") : juce::String (v, 1) + " dB"; }, plain },
    { "slideHold", "slideHold", "Slide Hold", 0.0f, 1.0f, 0.0f, 1.0f, 0.8f,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% held"; },
      [] (const juce::String& s) { return s.getFloatValue() * 0.01f; } },
    { "outFrets", "outFrets", "Out Frets", 1.0f, 12.0f, 1.0f, 1.0f, 7.0f,
      [] (float v) { return juce::String (juce::roundToInt (v)) + (juce::roundToInt (v) == 1 ? " fret" : " frets"); }, plain },
    { "tune", "tune", "Tune", -100.0f, 100.0f, 0.0f, 1.0f, 0.0f, [] (float v) { return signedText (v, 0, " ct"); }, plain },
    { "level", "level", "Level", -24.0f, 12.0f, 0.0f, 1.0f, 0.0f, [] (float v) { return signedText (v, 1, " dB"); }, plain },
    { "ampDrive", "ampDrive", "Amp Drive", 0.0f, 1.0f, 0.0f, 1.0f, 0.3f, percent, percentValue },
    { "ampBlend", "ampBlend", "Amp Blend", 0.0f, 1.0f, 0.0f, 1.0f, 0.6f,
      [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "% driven"; }, percentValue },
    { "ampBass", "ampBass", "Amp Bass", -15.0f, 15.0f, 0.0f, 1.0f, 0.0f, eqDb, plain },
    { "ampMid", "ampMid", "Amp Mid", -15.0f, 15.0f, 0.0f, 1.0f, 0.0f, eqDb, plain },
    { "ampMidFreq", "ampMidFreq", "Amp Mid Freq", 200.0f, 3000.0f, 0.0f, kernels::skewForCentre (200.0f, 3000.0f, 700.0f), 700.0f,
      [] (float v) { return v < 1000.0f ? juce::String (juce::roundToInt (v)) + " Hz" : juce::String (v / 1000.0f, 2) + " kHz"; },
      [] (const juce::String& s) { return s.containsIgnoreCase ("k") ? s.getFloatValue() * 1000.0f : s.getFloatValue(); } },
    { "ampTreble", "ampTreble", "Amp Treble", -15.0f, 15.0f, 0.0f, 1.0f, 0.0f, eqDb, plain },
    { "ampLevel", "ampLevel", "Amp Level", -24.0f, 12.0f, 0.0f, 1.0f, 0.0f, eqDb, plain },
}};

namespace
{
    using namespace kernels::layout;
    using B = ElectricBassKernel;

    constexpr Item electricBassItems[] {
        section ("Right Hand"),
            knob (B::pick, "Pluck", Size::large),
            knob (B::mute, "Palm Mute", Size::medium),

        section ("Attack"),
            knob (B::attack, "Attack", Size::medium),
            knob (B::attackEq, "Evenness", Size::medium),

        section ("Tone"),
            knob (B::tone, "Tone", Size::large),
            knob (B::body, "Body", Size::medium),
            knob (B::buzz, "Fret Buzz", Size::medium),

        section ("Sustain", 0, true),
            knob (B::sustain, "Sustain", Size::large),

        pageRow(),
        // What a note played over a held one does: Slide Time and Slide Hold
        // for a slide, Fret Tap for a hammer-on, Out Frets for a slide off
        // the end of a note.
        section ("Left Hand"),
            knob (B::slideTime, "Slide Time", Size::medium),
            knob (B::slideHold, "Slide Hold", Size::medium),
            knob (B::tap, "Fret Tap", Size::medium),
            knob (B::outFrets, "Out Frets", Size::small),

        section ("Setup", 0, true),
            knob (B::tune, "Tune", Size::medium),
            knob (B::level, "Level", Size::large),

        pageRow(),
        // Last in the chain, as on stage. Whether it is on is a switch of the
        // plugin's, not a parameter: a preset sets it.
        section ("Amp"),
            knob (B::ampDrive, "Drive", Size::large),
            knob (B::ampBass, "Bass", Size::medium),
            knob (B::ampMid, "Mid", Size::medium),
            knob (B::ampMidFreq, "Mid Freq", Size::small),
            knob (B::ampTreble, "Treble", Size::medium),
            knob (B::ampBlend, "Blend", Size::medium),
            knob (B::ampLevel, "Level", Size::medium),
    };
} // namespace

const kernels::layout::EditorLayout ElectricBassKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "electric-bass", .parameters = parameters, .items = electricBassItems
};

} // namespace carve::plugins
