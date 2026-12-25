#include "Slate.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace carve::kernels::slate
{

namespace
{
    float noteToHz (float note) noexcept
    {
        return 440.0f * std::exp2 ((note - 69.0f) * (1.0f / 12.0f));
    }

    // Values as text.
    juce::String plain (float v)       { return juce::String (v, 2); }
    juce::String whole (float v)       { return juce::String (juce::roundToInt (v)); }
    juce::String decibels (float v)    { return v <= -99.5f ? juce::String ("-inf dB") : juce::String (v, 1) + " dB"; }
    juce::String seconds (float v)     { return v < 1.0f ? juce::String (juce::roundToInt (v * 1000.0f)) + " ms" : juce::String (v, 2) + " s"; }
    juce::String percent (float v)     { return juce::String (juce::roundToInt (v)) + "%"; }
    juce::String semitones (float v)   { return juce::String (juce::roundToInt (v)) + " st"; }
    juce::String cents (float v)       { return juce::String (juce::roundToInt (v)) + " ct"; }
    juce::String hertz (float v)       { return juce::String (v, v < 10.0f ? 2 : 1) + " Hz"; }
    juce::String milliseconds (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }
    juce::String cutoff (float v)
    {
        const auto hz = noteToHz (v);
        return hz < 1000.0f ? juce::String (juce::roundToInt (hz)) + " Hz" : juce::String (hz / 1000.0f, 1) + " kHz";
    }
    juce::String beats (float v)       { return juce::String (v, 2) + " beats"; }
    float number (const juce::String& s)  { return s.getFloatValue(); }
    float secondsFrom (const juce::String& s)
    {
        return s.containsIgnoreCase ("ms") ? s.getFloatValue() * 0.001f : s.getFloatValue();
    }
    float cutoffFrom (const juce::String& s)
    {
        auto hz = s.getFloatValue() * (s.containsIgnoreCase ("k") ? 1000.0f : 1.0f);
        return 69.0f + 12.0f * std::log2 (juce::jmax (1.0f, hz) / 440.0f);
    }

    template <int Choices>
    juce::String choiceText (float v, const char* const (&names)[Choices])
    {
        return names[juce::jlimit (0, Choices - 1, juce::roundToInt (v))];
    }

    const char* const waveNames[] { "Off", "Sine", "Square", "Saw", "Triangle", "Noise" };
    const char* const filterNames[] { "Off", "Low Pass", "High Pass", "Band Pass", "Notch" };
    const char* const modeNames[] { "Mono", "Legato", "Poly" };
    const char* const lfoWaveNames[] { "Off", "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Random" };
    const char* const lfoTargetNames[] { "Off", "Pitch", "Filter", "Width" };
    const char* const offOn[] { "Off", "On" };
} // namespace

#define SLATE_OSC(n, waveDefault) \
    { "waveShape" #n, "waveShape" #n, NEEDS_TRANS ("Wave"), 0.0f, 5.0f, 1.0f, 1.0f, waveDefault, \
      [] (float v) { return choiceText (v, waveNames); }, number }, \
    { "tune" #n, "tune" #n, NEEDS_TRANS ("Tune"), -36.0f, 36.0f, 1.0f, 1.0f, 0.0f, semitones, number }, \
    { "fineTune" #n, "fineTune" #n, NEEDS_TRANS ("Fine Tune"), -100.0f, 100.0f, 0.0f, 1.0f, 0.0f, cents, number }, \
    { "level" #n, "level" #n, NEEDS_TRANS ("Level"), -100.0f, 0.0f, 0.0f, 4.0f, 0.0f, decibels, number }, \
    { "pulseWidth" #n, "pulseWidth" #n, NEEDS_TRANS ("Pulse Width"), 0.01f, 0.99f, 0.0f, 1.0f, 0.5f, plain, number }, \
    { "voices" #n, "voices" #n, NEEDS_TRANS ("Unison"), 1.0f, 8.0f, 1.0f, 1.0f, 1.0f, whole, number }, \
    { "detune" #n, "detune" #n, NEEDS_TRANS ("Detune"), 0.0f, 1.0f, 0.0f, 0.5f, 0.0f, plain, number }, \
    { "spread" #n, "spread" #n, NEEDS_TRANS ("Spread"), -100.0f, 100.0f, 0.0f, 1.0f, 0.0f, percent, number }, \
    { "pan" #n, "pan" #n, NEEDS_TRANS ("Pan"), -1.0f, 1.0f, 0.0f, 1.0f, 0.0f, plain, number }

// 4OSC's property names, ranges and defaults: a patch written for it reads
// the same here. But for Detune, which goes to twice 4OSC's half a semitone,
// for a wide saw stack; its knob is finer at the bottom, and its middle is
// still a quarter.
const std::array<ParameterInfo, Slate::numParameters> Slate::parameters {{
    SLATE_OSC (1, 1.0f), SLATE_OSC (2, 0.0f), SLATE_OSC (3, 0.0f), SLATE_OSC (4, 0.0f),

    { "ampAttack", "ampAttack", NEEDS_TRANS ("Amp Attack"), 0.001f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },
    { "ampDecay", "ampDecay", NEEDS_TRANS ("Amp Decay"), 0.001f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },
    { "ampSustain", "ampSustain", NEEDS_TRANS ("Amp Sustain"), 0.0f, 100.0f, 0.0f, 1.0f, 80.0f, percent, number },
    { "ampRelease", "ampRelease", NEEDS_TRANS ("Amp Release"), 0.001f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },
    { "ampVelocity", "ampVelocity", NEEDS_TRANS ("Amp Velocity"), 0.0f, 100.0f, 0.0f, 1.0f, 100.0f, percent, number },
    { "ampAnalog", "ampAnalog", NEEDS_TRANS ("Analog"), 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
      [] (float v) { return choiceText (v, offOn); }, number },

    { "filterType", "filterType", NEEDS_TRANS ("Filter Type"), 0.0f, 4.0f, 1.0f, 1.0f, 0.0f,
      [] (float v) { return choiceText (v, filterNames); }, number },
    { "filterSlope", "filterSlope", NEEDS_TRANS ("Filter Slope"), 12.0f, 24.0f, 12.0f, 1.0f, 12.0f,
      [] (float v) { return juce::String (juce::roundToInt (v)) + " dB"; }, number },
    { "filterFreq", "filterFreq", NEEDS_TRANS ("Filter Freq"), 0.0f, 135.076232f, 0.0f, 1.0f, 69.0f, cutoff, cutoffFrom },
    { "filterResonance", "filterResonance", NEEDS_TRANS ("Filter Resonance"), 0.0f, 100.0f, 0.0f, 1.0f, 0.5f, percent, number },
    { "filterAmount", "filterAmount", NEEDS_TRANS ("Filter Amount"), -1.0f, 1.0f, 0.0f, 1.0f, 0.0f, plain, number },
    { "filterKey", "filterKey", NEEDS_TRANS ("Filter Key"), 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, percent, number },
    { "filterVelocity", "filterVelocity", NEEDS_TRANS ("Filter Velocity"), 0.0f, 100.0f, 0.0f, 1.0f, 0.0f, percent, number },
    { "filterAttack", "filterAttack", NEEDS_TRANS ("Filter Attack"), 0.0f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },
    { "filterDecay", "filterDecay", NEEDS_TRANS ("Filter Decay"), 0.0f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },
    { "filterSustain", "filterSustain", NEEDS_TRANS ("Filter Sustain"), 0.0f, 100.0f, 0.0f, 1.0f, 80.0f, percent, number },
    { "filterRelease", "filterRelease", NEEDS_TRANS ("Filter Release"), 0.0f, 60.0f, 0.0f, 0.2f, 0.1f, seconds, secondsFrom },

    { "voiceMode", "voiceMode", NEEDS_TRANS ("Voice Mode"), 0.0f, 2.0f, 1.0f, 1.0f, 2.0f,
      [] (float v) { return choiceText (v, modeNames); }, number },
    { "voices", "voices", NEEDS_TRANS ("Voices"), 1.0f, 32.0f, 1.0f, 1.0f, 32.0f, whole, number },
    { "legato", "legato", NEEDS_TRANS ("Glide"), 0.0f, 500.0f, 0.0f, 1.0f, 0.0f, milliseconds, number },
    { "masterLevel", "masterLevel", NEEDS_TRANS ("Level"), -100.0f, 0.0f, 0.0f, 4.0f, 0.0f, decibels, number },

    { "lfoWaveShape1", "lfoWaveShape1", NEEDS_TRANS ("LFO Wave"), 0.0f, 6.0f, 1.0f, 1.0f, 1.0f,
      [] (float v) { return choiceText (v, lfoWaveNames); }, number },
    { "lfoSync1", "lfoSync1", NEEDS_TRANS ("LFO Sync"), 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,
      [] (float v) { return choiceText (v, offOn); }, number },
    { "lfoRate1", "lfoRate1", NEEDS_TRANS ("LFO Rate"), 0.0f, 500.0f, 0.0f, 0.3f, 1.0f, hertz, number },
    { "lfoDepth1", "lfoDepth1", NEEDS_TRANS ("LFO Depth"), 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, plain, number },
    { "lfoBeat1", "lfoBeat1", NEEDS_TRANS ("LFO Beats"), 0.25f, 8.0f, 0.25f, 1.0f, 1.0f, beats, number },
    { "lfoDestination1", "lfoDestination1", NEEDS_TRANS ("LFO Target"), 0.0f, 3.0f, 1.0f, 1.0f, 0.0f,
      [] (float v) { return choiceText (v, lfoTargetNames); }, number },
}};

#undef SLATE_OSC

namespace
{
    using namespace layout;
    using S = Slate;

    // One oscillator's box. Names inside a titled box do not repeat what the
    // box says: "Tune", not "Tune 1", inside a section called "OSC 1". Level
    // first: the mix between the two oscillators is the sound.
    #define SLATE_OSC_SECTION(i, title) \
        section (title), \
            choice (S::oscillator (i, S::waveShape), "Off|Sine|Square|Saw|Triangle|Noise", "", NEEDS_TRANS ("Wave")), \
            knob (S::oscillator (i, S::level), "Level", Size::large), \
            knob (S::oscillator (i, S::tune), "Tune", Size::medium), \
            knob (S::oscillator (i, S::fineTune), "Fine", Size::medium), row(), \
            knob (S::oscillator (i, S::unison), "Unison", Size::small), \
            knob (S::oscillator (i, S::detune), "Detune", Size::small), \
            knob (S::oscillator (i, S::spread), "Spread", Size::small), row(), \
            knob (S::oscillator (i, S::pulseWidth), "Pulse W", Size::small), \
            knob (S::oscillator (i, S::pan), "Pan", Size::small)

    // Two bands, by how often they are reached for: the signal path, then
    // what is done *to* a sound that already works. Oscillators 3 and 4 are
    // left out on purpose (two are enough for a detuned pair or an octave
    // stack); a preset may still use them.
    constexpr Item slateItems[] {
        SLATE_OSC_SECTION (0, "OSC 1"),
        SLATE_OSC_SECTION (1, "OSC 2"),

        section ("FILTER"),
            choice (S::filterType, "Off|Low Pass|High Pass|Band Pass|Notch", "", NEEDS_TRANS ("Filter type")),
            choice (S::filterSlope, "12 dB|24 dB", "12|24", NEEDS_TRANS ("Filter slope")),
            knob (S::filterFreq, "Cutoff", Size::large),
            knob (S::filterResonance, "Reso", Size::medium),
            knob (S::filterAmount, "Env Amt", Size::medium), row(),
            knob (S::filterKey, "Key Trk", Size::small),
            knob (S::filterVelocity, "Velocity", Size::small), row(),
            // The filter's own envelope, small: it only does anything
            // through Env Amt, the knob to reach for first.
            knob (S::filterAttack, "Env A", Size::small),
            knob (S::filterDecay, "Env D", Size::small),
            knob (S::filterSustain, "Env S", Size::small),
            knob (S::filterRelease, "Env R", Size::small),

        section ("AMP"),
            toggle (S::ampAnalog, "Analog"),
            knob (S::ampAttack, "Attack", Size::medium),
            knob (S::ampDecay, "Decay", Size::medium),
            knob (S::ampSustain, "Sustain", Size::medium),
            knob (S::ampRelease, "Release", Size::medium), row(),
            knob (S::ampVelocity, "Velocity", Size::small),

        // The master level, on its own and the biggest knob on the panel.
        section ("OUT", 0, true),
            knob (S::masterLevel, "Level", Size::xlarge),

        pageRow(),
        section ("VOICE"),
            choice (S::voiceMode, "Mono|Legato|Poly", "", NEEDS_TRANS ("Voice mode")),
            knob (S::polyVoices, "Poly", Size::small),
            knob (S::glide, "Glide", Size::small),

        section ("LFO"),
            choice (S::lfoWaveShape, "Off|Sine|Triangle|Saw Up|Saw Down|Square|Random", "", NEEDS_TRANS ("LFO wave")),
            // Where it goes, without which none of the rest of this box
            // does anything at all.
            choice (S::lfoDestination, "Off|Pitch|Filter|Width", "", NEEDS_TRANS ("What LFO 1 moves")),
            toggle (S::lfoSync, "Sync"),
            knob (S::lfoRate, "Rate", Size::medium),
            knob (S::lfoDepth, "Depth", Size::medium),
            // Only used while Sync is on, where the rate comes from the tempo.
            knob (S::lfoBeat, "Beats", Size::small),
    };

    #undef SLATE_OSC_SECTION
} // namespace

const layout::EditorLayout Slate::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "slate", .parameters = parameters, .items = slateItems
};

} // namespace carve::kernels::slate
