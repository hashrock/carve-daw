#include "Slate.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace carve::kernels::slate
{

namespace
{
    constexpr float twoPi = 6.283185307179586f;

    // How far the filter envelope at full Env Amt moves the cutoff: 4OSC's
    // range (its filterAmount times 137 semitones). And what LFO 1 at full
    // depth moves for each target: 4OSC's ranges, read off its parameters
    // (Slate's panel used the same depths when it wrote 4OSC's matrix).
    constexpr float envelopeSemitones = 137.0f;
    constexpr float lfoPitchSemitones = 0.5f;
    constexpr float lfoFilterSemitones = 33.77f;
    constexpr float lfoWidth = 0.343f;

    constexpr float bendRange = 2.0f;

    // Noise at 4OSC's level: its noise was Gaussian with a standard deviation
    // of 0.1, this is uniform over +-1 (an RMS of 1 / sqrt 3), scaled to the
    // same RMS.
    constexpr float noiseLevel = 0.17320508f;

    // The amp envelope's curves, as 4OSC's (tracktion's ExpEnvelope): how far
    // past its end each segment aims, as a share of full scale. "Analog"
    // attacks aim well over the top (a capacitor charging towards a higher
    // rail) and decays and releases just under; otherwise every segment aims
    // 96 dB past its end, which is close to a straight line in dB.
    constexpr float analogAttackOvershoot = 0.60653066f;   // exp (-0.5)
    constexpr float analogFallOvershoot = 0.006737947f;    // exp (-5)
    constexpr float plainOvershoot = 1.5848932e-5f;        // -96 dB

    float noteToHz (float note) noexcept
    {
        return 440.0f * std::exp2 ((note - 69.0f) * (1.0f / 12.0f));
    }

    float dbToLevel (float db) noexcept
    {
        return db <= -99.5f ? 0.0f : dbToGain (db);
    }

    // A note-on's velocity, 0 to 1, as 4OSC read it: through
    // juce::MPEValue::from7BitInt and asUnsignedFloat, which put 64 at the
    // middle of a 14-bit range and 127 at its top.
    float velocityFrom (int midiVelocity) noexcept
    {
        const auto as14Bit = midiVelocity <= 64 ? midiVelocity << 7
                                                : (int) ((float) (midiVelocity - 64) * 8191.0f / 63.0f) + 8192;
        return (float) as14Bit / 16383.0f;
    }

    // 4OSC's velocity curve: steep, so a soft note is much softer than its
    // velocity says (-8 dB at 100, -12 dB at 88). Sensitivity blends it
    // towards full level.
    float velocityToGain (float velocity, float sensitivity) noexcept
    {
        const auto v = velocity * sensitivity + 1.0f - sensitivity;
        return juce::jlimit (0.0f, 1.0f, v * std::pow (25.0f, v) * 0.04f);
    }

    // The correction a polyBLEP adds around a step of 2 at phase 0.
    float blep (float t, float dt) noexcept
    {
        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }
        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }
        return 0.0f;
    }

    std::uint32_t nextBits (std::uint32_t& state) noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }

    float nextNoise (std::uint32_t& state) noexcept
    {
        return (float) nextBits (state) * (2.0f / 4294967295.0f) - 1.0f;
    }

    float oscillate (int wave, float phase, float dt, float width, std::uint32_t& noise) noexcept
    {
        switch (wave)
        {
            case Slate::waveSine:
                return std::sin (twoPi * phase);
            case Slate::waveSquare:
            {
                auto shifted = phase - width;
                if (shifted < 0.0f)
                    shifted += 1.0f;
                // Centred: a narrow pulse's offset is not part of its sound.
                return (phase < width ? 1.0f : -1.0f) + blep (phase, dt) - blep (shifted, dt) - (2.0f * width - 1.0f);
            }
            case Slate::waveSaw:
                return 2.0f * phase - 1.0f - blep (phase, dt);
            case Slate::waveTriangle:
                return 1.0f - 4.0f * std::abs (phase - 0.5f);
            case Slate::waveNoise:
                return nextNoise (noise) * noiseLevel;
            default:
                return 0.0f;
        }
    }

    // Where voice u of a unison stack of count sits: its pitch, -1 (lowest)
    // to 1 (highest), and its side, -1 (left) to 1 (right).
    //
    // The pitches are unevenly spaced, closer together around the middle:
    // evenly spaced, every neighbouring pair beats at the same rate and the
    // whole stack pulses with it. An odd stack keeps one voice on the note,
    // in the middle. The rest sit on both sides in pairs, the two as far from
    // the note on opposite sides, so neither side is louder or sharper.
    struct UnisonPlace
    {
        float pitch = 0.0f, side = 0.0f;
    };

    UnisonPlace unisonPlace (int u, int count) noexcept
    {
        if (count < 2)
            return {};

        const auto t = 2.0f * (float) u / (float) (count - 1) - 1.0f;
        const auto within = 1.0f - t * t;
        const auto pitch = t - 0.55f * t * within + 0.12f * t * t * within;

        const auto pair = juce::jmin (u, count - 1 - u);
        const bool right = (pair % 2 == 0) == (t < 0.0f);
        const auto side = juce::exactlyEqual (t, 0.0f) ? 0.0f : 0.5f + 0.5f * std::abs (t);
        return { pitch, right ? side : -side };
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

Slate::Slate()
{
    // Each voice's noise starts somewhere of its own, the same every time.
    std::uint32_t seed = 0x9e3779b9u;
    for (auto& voice : voices)
    {
        seed = seed * 1664525u + 1013904223u;
        voice.noise = seed | 1u;
    }
}

void Slate::prepare (const ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
}

bool Slate::isMonophonic (const ProcessBlock& block) const noexcept
{
    return juce::roundToInt (block.parameters[voiceMode]) != poly;
}

Slate::AmpRates Slate::ampRatesFor (float attackSeconds, float decaySeconds, float sustainLevel,
                                   float releaseSeconds, bool analog) const noexcept
{
    const auto samples = [this] (float s) { return juce::jmax (1.0f, s * (float) sampleRate); };
    const auto attackOvershoot = analog ? analogAttackOvershoot : plainOvershoot;
    const auto fallOvershoot = analog ? analogFallOvershoot : plainOvershoot;

    // Each segment covers full scale, plus its overshoot, in its time.
    const auto coefficient = [&samples] (float overshoot, float seconds)
    {
        return std::exp (-std::log ((1.0f + overshoot) / overshoot) / samples (seconds));
    };

    AmpRates r;
    r.sustain = sustainLevel;
    r.attackCoeff = coefficient (attackOvershoot, attackSeconds);
    r.attackOffset = (1.0f + attackOvershoot) * (1.0f - r.attackCoeff);
    r.decayCoeff = coefficient (fallOvershoot, decaySeconds);
    r.decayOffset = (sustainLevel - fallOvershoot) * (1.0f - r.decayCoeff);
    r.releaseCoeff = coefficient (fallOvershoot, releaseSeconds);
    r.releaseOffset = -fallOvershoot * (1.0f - r.releaseCoeff);
    return r;
}

Slate::FilterRates Slate::filterRatesFor (const ProcessBlock& block) const noexcept
{
    const auto& p = block.parameters;
    const auto perSample = [this] (float seconds)
    {
        return seconds > 0.0f ? (float) (1.0 / ((double) seconds * sampleRate)) : 0.0f;
    };

    return { perSample (p[filterAttack]), perSample (p[filterDecay]), perSample (p[filterRelease]),
             p[filterSustain] * 0.01f };
}

float Slate::step (Envelope& e, const AmpRates& r) noexcept
{
    switch (e.stage)
    {
        case Envelope::idle:
            return 0.0f;

        case Envelope::attack:
            e.level = r.attackOffset + e.level * r.attackCoeff;
            if (e.level >= 1.0f)
            {
                e.level = 1.0f;
                e.stage = Envelope::decay;
            }
            break;

        case Envelope::decay:
            e.level = r.decayOffset + e.level * r.decayCoeff;
            if (e.level <= r.sustain)
            {
                e.level = r.sustain;
                e.stage = Envelope::sustain;
            }
            break;

        case Envelope::sustain:
            e.level = r.sustain;
            break;

        case Envelope::release:
            e.level = r.releaseOffset + e.level * r.releaseCoeff;
            if (e.level <= 0.0f)
            {
                e.level = 0.0f;
                e.stage = Envelope::idle;
            }
            break;
    }

    return e.level;
}

float Slate::step (Envelope& e, const FilterRates& r) noexcept
{
    switch (e.stage)
    {
        case Envelope::idle:
            return 0.0f;

        case Envelope::attack:
            e.level += r.attack;
            if (e.level >= 1.0f)
            {
                e.level = 1.0f;
                e.stage = r.decay > 0.0f ? Envelope::decay : Envelope::sustain;
            }
            break;

        case Envelope::decay:
            e.level -= r.decay;
            if (e.level <= r.sustain)
            {
                e.level = r.sustain;
                e.stage = Envelope::sustain;
            }
            break;

        case Envelope::sustain:
            e.level = r.sustain;
            break;

        case Envelope::release:
            e.level -= r.release;
            if (e.level <= 0.0f)
            {
                e.level = 0.0f;
                e.stage = Envelope::idle;
            }
            break;
    }

    return e.level;
}

// A segment of no time is skipped, from wherever the envelope is.
void Slate::start (Envelope& e, const FilterRates& r) noexcept
{
    if (r.attack > 0.0f)
        e.stage = Envelope::attack;
    else if (r.decay > 0.0f)
    {
        e.stage = Envelope::decay;
        e.level = 1.0f;
    }
    else if (r.sustain > 0.0f)
    {
        e.stage = Envelope::sustain;
        e.level = r.sustain;
    }
    else if (r.release > 0.0f)
        e.stage = Envelope::release;
    else
    {
        e.stage = Envelope::idle;
        e.level = 0.0f;
    }
}

void Slate::stopVoice (Voice& voice, const ProcessBlock& block) const noexcept
{
    // A silent amp envelope has nothing to release.
    voice.amp.stage = voice.amp.level > 0.0f ? Envelope::release : Envelope::idle;

    if (filterRatesFor (block).release > 0.0f)
        voice.filterEnv.stage = Envelope::release;
    else
        voice.filterEnv = {};
}

void Slate::startVoice (Voice& voice, int note, float velocity, bool glideFromCurrent, const ProcessBlock& block) noexcept
{
    const bool wasSounding = voice.active && voice.amp.isOn();

    voice.note = note;
    voice.velocity = velocity;
    voice.age = nextAge++;
    voice.held = true;
    voice.sustained = false;
    voice.cut = false;
    glideTo (voice, note, glideFromCurrent && wasSounding, block);

    // A note from silence starts every oscillator at a random phase, as
    // 4OSC's did: a unison stack is then as loud as its voices' powers add
    // up to, on average, rather than whatever one fixed set of phases makes
    // of it. A voice still sounding runs on, without a click.
    if (! wasSounding)
        for (auto& phases : voice.phase)
            for (auto& phase : phases)
                phase = (double) nextBits (phaseNoise) / 4294967296.0;

    // The LFO starts over with each note, as 4OSC's per-voice LFO did, but
    // for a mono voice's next note while it still sounds (4OSC's legato).
    // Running on through the song instead, a slow LFO on the pitch left
    // every note wherever it had got to: up to half a semitone out.
    if (! wasSounding || ! glideFromCurrent)
    {
        voice.lfoPhase = 0.0;
        voice.lfoValue = lfoAt (voice, block);
    }

    // From wherever the envelopes are: a stolen or retriggered voice picks
    // up where it was rather than clicking down to silence first.
    voice.amp.stage = Envelope::attack;
    start (voice.filterEnv, filterRatesFor (block));
    voice.active = true;
    voice.stale = true;
}

// Glide as 4OSC's: a straight line in pitch, from where the voice is to the
// new note, in the Glide time.
void Slate::glideTo (Voice& voice, int note, bool slide, const ProcessBlock& block) const noexcept
{
    voice.targetPitch = (float) note;
    const auto glideMs = block.parameters[glide];

    if (slide && glideMs > 0.0f)
    {
        voice.glideStep = (voice.targetPitch - voice.pitch) / juce::jmax (1.0f, glideMs * 0.001f * (float) sampleRate);
    }
    else
    {
        voice.pitch = voice.targetPitch;
        voice.glideStep = 0.0f;
    }
}

// Voice mode turned with notes sounding. Into Mono or Legato, the newest note
// (of those held, else on the pedal, else fading) is the one voice from here
// on, and the rest are let go: no note-off would look for them again. Into
// Poly there is nothing to do, the one voice ends with its key.
void Slate::followVoiceMode (const ProcessBlock& block) noexcept
{
    if (isMonophonic (block) == monophonic)
        return;

    monophonic = ! monophonic;
    if (! monophonic)
        return;

    const auto rank = [] (const Voice& v) { return std::tuple (v.held, v.sustained, v.age); };
    int newest = -1;
    for (int i = 0; i < maxVoices; ++i)
        if (const auto& v = voices[(size_t) i]; v.active && (newest < 0 || rank (v) > rank (voices[(size_t) newest])))
            newest = i;

    if (newest < 0)
        return;

    monoVoice = newest;
    for (int i = 0; i < maxVoices; ++i)
        if (auto& voice = voices[(size_t) i]; i != newest && voice.active && (voice.held || voice.sustained))
        {
            voice.held = voice.sustained = false;
            stopVoice (voice, block);
        }
}

void Slate::noteOn (int note, float velocity, const ProcessBlock& block) noexcept
{
    // The key goes on top of the stack: once per note-on, so a key struck
    // again before its first note-off is still held after that note-off.
    // In every mode, for a switch between them.
    if (numHeld == (int) heldNotes.size())
    {
        std::copy (heldNotes.begin() + 1, heldNotes.end(), heldNotes.begin());
        --numHeld;
    }
    heldNotes[(size_t) numHeld++] = note;

    if (isMonophonic (block))
    {
        // A new key, held over the last or not: the pitch glides from where
        // it is (as far as Glide says), and the envelopes start again from
        // where they are at the new velocity, as 4OSC's legato did.
        startVoice (voices[(size_t) monoVoice], note, velocity, true, block);
        return;
    }

    // Poly: a free voice, else the quietest of those let go, else the oldest.
    const auto limit = juce::jlimit (1, maxVoices, juce::roundToInt (block.parameters[polyVoices]));
    Voice* chosen = nullptr;
    int sounding = 0;

    for (int i = 0; i < maxVoices; ++i)
        if (voices[(size_t) i].active)
            ++sounding;

    if (sounding < limit)
        for (int i = 0; i < maxVoices && chosen == nullptr; ++i)
            if (! voices[(size_t) i].active)
                chosen = &voices[(size_t) i];

    if (chosen == nullptr)
    {
        for (auto& v : voices)
            if (v.active && ! v.held && ! v.sustained && (chosen == nullptr || v.amp.level < chosen->amp.level))
                chosen = &v;

        if (chosen == nullptr)
            for (auto& v : voices)
                if (v.active && (chosen == nullptr || v.age < chosen->age))
                    chosen = &v;
    }

    if (chosen != nullptr)
        startVoice (*chosen, note, velocity, false, block);
}

void Slate::noteOff (int note, const ProcessBlock& block) noexcept
{
    auto* end = heldNotes.data() + numHeld;
    if (auto* found = std::find (heldNotes.data(), end, note); found != end)
    {
        std::copy (found + 1, end, found);
        --numHeld;
    }

    if (isMonophonic (block))
    {
        auto& voice = voices[(size_t) monoVoice];
        if (! voice.active || ! voice.held || voice.note != note
             || std::find (heldNotes.data(), heldNotes.data() + numHeld, note) != heldNotes.data() + numHeld)
            return;

        if (numHeld > 0)
        {
            // Back to the key still held, as a monosynth does.
            const auto previous = heldNotes[(size_t) numHeld - 1];
            if (juce::roundToInt (block.parameters[voiceMode]) == legato)
            {
                voice.note = previous;
                glideTo (voice, previous, true, block);
                voice.stale = true;
            }
            else
            {
                startVoice (voice, previous, voice.velocity, true, block);
            }
            return;
        }

        voice.held = false;
        if (pedalDown)
            voice.sustained = true;
        else
            stopVoice (voice, block);
        return;
    }

    // One note-off ends one note: the oldest still held on this key. Two
    // notes on one key at once (struck again before let go) end one each,
    // whichever order a host puts a note-off and a note-on that share an
    // instant in.
    Voice* oldest = nullptr;
    for (auto& voice : voices)
        if (voice.active && voice.held && voice.note == note && (oldest == nullptr || voice.age < oldest->age))
            oldest = &voice;

    if (oldest != nullptr)
    {
        oldest->held = false;
        if (pedalDown)
            oldest->sustained = true;
        else
            stopVoice (*oldest, block);
    }
}

void Slate::releaseAll (bool quickly, const ProcessBlock& block) noexcept
{
    numHeld = 0;
    pedalDown = false;

    for (auto& voice : voices)
        if (voice.active)
        {
            voice.cut = voice.cut || quickly;
            voice.held = voice.sustained = false;
            stopVoice (voice, block);
        }
}

void Slate::handle (const juce::MidiMessage& m, const ProcessBlock& block) noexcept
{
    if (m.isNoteOn())
        noteOn (m.getNoteNumber(), velocityFrom (m.getVelocity()), block);
    else if (m.isNoteOff())
        noteOff (m.getNoteNumber(), block);
    else if (m.isPitchWheel())
    {
        bendSemitones = (float) (m.getPitchWheelValue() - 8192) / 8192.0f * bendRange;
        for (auto& voice : voices)
            voice.stale = true;
    }
    else if (m.isSustainPedalOn())
        pedalDown = true;
    else if (m.isSustainPedalOff())
    {
        pedalDown = false;
        for (auto& voice : voices)
            if (voice.active && voice.sustained)
            {
                voice.sustained = false;
                stopVoice (voice, block);
            }
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
        releaseAll (m.isAllSoundOff(), block);
}

float Slate::lfoAt (const Voice& voice, const ProcessBlock& block) const noexcept
{
    const auto shape = juce::roundToInt (block.parameters[lfoWaveShape]);
    const auto phase = (float) voice.lfoPhase;
    float value = 0.0f;

    switch (shape)
    {
        case lfoSine:      value = std::sin (twoPi * phase); break;
        case lfoTriangle:  value = 1.0f - 4.0f * std::abs (phase - 0.5f); break;
        case lfoSawUp:     value = 2.0f * phase - 1.0f; break;
        case lfoSawDown:   value = 1.0f - 2.0f * phase; break;
        case lfoSquare:    value = phase < 0.5f ? 1.0f : -1.0f; break;
        case lfoRandom:    value = voice.lfoHeld; break;
        default:           break;
    }

    return value * block.parameters[lfoDepth];
}

void Slate::advanceLfo (Voice& voice, const ProcessBlock& block, int numSamples) noexcept
{
    const bool synced = block.parameters[lfoSync] >= 0.5f;
    const auto hz = synced ? block.bpm / 60.0 / juce::jmax (0.0625, (double) block.parameters[lfoBeat])
                           : (double) block.parameters[lfoRate];

    voice.lfoPhase += hz * numSamples / sampleRate;
    if (voice.lfoPhase >= 1.0)
    {
        voice.lfoPhase -= std::floor (voice.lfoPhase);
        voice.lfoHeld = nextNoise (lfoNoise);
    }
}

void Slate::refresh (Voice& voice, const ProcessBlock& block, float lfo) noexcept
{
    const auto& p = block.parameters;
    const auto target = juce::roundToInt (p[lfoDestination]);
    const auto pitchMod = bendSemitones + (target == toPitch ? lfo * lfoPitchSemitones : 0.0f);

    for (int o = 0; o < numOscillators; ++o)
    {
        const auto count = juce::jlimit (1, maxUnison, juce::roundToInt (p[(size_t) oscillator (o, unison)]));
        const auto base = voice.pitch + std::round (p[(size_t) oscillator (o, tune)])
                          + p[(size_t) oscillator (o, fineTune)] * 0.01f + pitchMod;
        const auto detuneSemis = p[(size_t) oscillator (o, detune)];
        const auto spreadAmount = p[(size_t) oscillator (o, spread)] * 0.01f;
        const auto centre = p[(size_t) oscillator (o, pan)];

        // The stack is as loud as one voice, however many it has and however
        // far they are spread: detuned voices add up by their power, and the
        // pan law below makes one x off the centre 1 + x^2 the power. 4OSC
        // divided by the count, which left seven voices 8.5 dB down.
        float power = 0.0f;
        for (int u = 0; u < count; ++u)
        {
            const auto side = spreadAmount * unisonPlace (u, count).side;
            power += 1.0f + side * side;
        }
        const auto gain = dbToLevel (p[(size_t) oscillator (o, level)]) / std::sqrt (power);

        for (int u = 0; u < maxUnison; ++u)
        {
            if (u >= count)
            {
                voice.increment[(size_t) o][(size_t) u] = 0.0f;
                voice.gainLeft[(size_t) o][(size_t) u] = voice.gainRight[(size_t) o][(size_t) u] = 0.0f;
                continue;
            }

            // Detune semitones from the lowest voice to the highest.
            const auto place = unisonPlace (u, count);
            const auto note = base + detuneSemis * 0.5f * place.pitch;
            voice.increment[(size_t) o][(size_t) u] = juce::jmin (0.45f, noteToHz (note) / (float) sampleRate);

            // 4OSC's pan law: each side's gain moves in a straight line, unity
            // in the middle and twice that at the edge.
            const auto panned = juce::jlimit (-1.0f, 1.0f, centre + spreadAmount * place.side);
            voice.gainLeft[(size_t) o][(size_t) u] = gain * (1.0f - panned);
            voice.gainRight[(size_t) o][(size_t) u] = gain * (1.0f + panned);
        }
    }

    // The cutoff, as a note number: the knob, the envelope (scaled by
    // velocity as far as Velocity says), key tracking from middle C, the LFO.
    const auto velocityShare = p[filterVelocity] * 0.01f;
    const auto envelopeDepth = p[filterAmount] * envelopeSemitones * (1.0f - velocityShare + velocityShare * voice.velocity);
    const auto cutoffNote = p[filterFreq] + envelopeDepth * voice.filterEnv.level
                            + p[filterKey] * 0.01f * ((float) voice.pitch - 60.0f)
                            + (target == toFilter ? lfo * lfoFilterSemitones : 0.0f);
    const auto hz = juce::jlimit (8.0f, (float) sampleRate * 0.45f, noteToHz (cutoffNote));

    // Zavalishin's state-variable filter: g from the prewarped cutoff, k the
    // damping, 1 / Q. With 4OSC's Q, it answers as 4OSC's biquads did:
    // resonance takes Q from 0.707 (no peak) to 70.7, and the second filter
    // of a 24 dB pair stays at 0.707.
    constexpr float butterworthQ = 0.70710678f;
    const auto g = std::tan (juce::MathConstants<float>::pi * hz / (float) sampleRate);
    voice.k[0] = (1.0f - juce::jlimit (0.0f, 1.0f, p[filterResonance] * 0.01f) * 0.99f) / butterworthQ;
    voice.k[1] = 1.0f / butterworthQ;

    for (int st = 0; st < 2; ++st)
    {
        voice.a1[st] = 1.0f / (1.0f + g * (g + voice.k[st]));
        voice.a2[st] = g * voice.a1[st];
        voice.a3[st] = g * voice.a2[st];
    }
}

void Slate::render (float* left, float* right, int numSamples, const ProcessBlock& block) noexcept
{
    const auto& p = block.parameters;

    const bool analog = p[ampAnalog] >= 0.5f;
    const auto ampRates = ampRatesFor (p[ampAttack], p[ampDecay], p[ampSustain] * 0.01f, p[ampRelease], analog);
    const auto cutRates = ampRatesFor (p[ampAttack], p[ampDecay], p[ampSustain] * 0.01f, 0.005f, analog);
    const auto filterRates = filterRatesFor (block);

    const auto kind = juce::roundToInt (p[filterType]);
    const auto stages = juce::roundToInt (p[filterSlope]) >= 24 ? 2 : 1;
    const auto velocityShare = p[ampVelocity] * 0.01f;
    const auto target = juce::roundToInt (p[lfoDestination]);

    int waves[numOscillators];
    float widths[numOscillators];

    for (int o = 0; o < numOscillators; ++o)
        waves[o] = juce::roundToInt (p[(size_t) oscillator (o, waveShape)]);

    for (int done = 0; done < numSamples;)
    {
        const auto n = juce::jmin (chunk - chunkPosition, numSamples - done);
        const bool chunkStarts = chunkPosition == 0;

        for (auto& voice : voices)
        {
            if (! voice.active)
                continue;

            if (chunkStarts)
            {
                voice.lfoValue = lfoAt (voice, block);
                advanceLfo (voice, block, chunk);

                if (voice.glideStep != 0.0f)
                {
                    voice.pitch += voice.glideStep * (float) chunk;
                    if (voice.glideStep > 0.0f ? voice.pitch >= voice.targetPitch : voice.pitch <= voice.targetPitch)
                    {
                        voice.pitch = voice.targetPitch;
                        voice.glideStep = 0.0f;
                    }
                }
                voice.stale = true;
            }

            if (voice.stale)
            {
                refresh (voice, block, voice.lfoValue);
                voice.stale = false;
            }

            for (int o = 0; o < numOscillators; ++o)
                widths[o] = juce::jlimit (0.01f, 0.99f, p[(size_t) oscillator (o, pulseWidth)]
                                                           + (target == toWidth ? voice.lfoValue * lfoWidth : 0.0f));

            const auto velocityGain = velocityToGain (voice.velocity, velocityShare);

            for (int s = 0; s < n; ++s)
            {
                float l = 0.0f, r = 0.0f;

                for (int o = 0; o < numOscillators; ++o)
                {
                    if (waves[o] == waveOff)
                        continue;

                    for (int u = 0; u < maxUnison; ++u)
                    {
                        const auto dt = voice.increment[(size_t) o][(size_t) u];
                        if (dt <= 0.0f)
                            break;

                        auto& phase = voice.phase[(size_t) o][(size_t) u];
                        const auto x = oscillate (waves[o], (float) phase, dt, widths[o], voice.noise);
                        phase += dt;
                        if (phase >= 1.0)
                            phase -= 1.0;

                        l += x * voice.gainLeft[(size_t) o][(size_t) u];
                        r += x * voice.gainRight[(size_t) o][(size_t) u];
                    }
                }

                // Velocity before the filter, as in 4OSC: it decides how hard
                // a 24 dB filter's clip is driven.
                l *= velocityGain;
                r *= velocityGain;

                if (kind != filterOff)
                {
                    float* io[2] { &l, &r };
                    for (int c = 0; c < 2; ++c)
                        for (int st = 0; st < stages; ++st)
                        {
                            // Between the two of a 24 dB pair, 4OSC clipped at full scale.
                            if (st > 0)
                                *io[c] = juce::jlimit (-1.0f, 1.0f, *io[c]);

                            auto& ic1 = voice.filter.ic1[st][c];
                            auto& ic2 = voice.filter.ic2[st][c];
                            const auto x = *io[c];
                            const auto v3 = x - ic2;
                            const auto v1 = voice.a1[st] * ic1 + voice.a2[st] * v3;
                            const auto v2 = ic2 + voice.a2[st] * ic1 + voice.a3[st] * v3;
                            ic1 = 2.0f * v1 - ic1;
                            ic2 = 2.0f * v2 - ic2;

                            switch (kind)
                            {
                                case lowPass:   *io[c] = v2; break;
                                case highPass:  *io[c] = x - voice.k[st] * v1 - v2; break;
                                // Unity at its peak, as an RBJ band pass is.
                                case bandPass:  *io[c] = voice.k[st] * v1; break;
                                default:        *io[c] = x - voice.k[st] * v1; break;
                            }
                        }
                }

                step (voice.filterEnv, filterRates);
                const auto gain = step (voice.amp, voice.cut ? cutRates : ampRates);

                left[done + s] += l * gain;
                right[done + s] += r * gain;
            }

            if (! voice.amp.isOn())
            {
                voice.active = false;
                voice.filterEnv = {};
                voice.filter = {};
            }
        }

        done += n;
        chunkPosition = (chunkPosition + n) % chunk;
    }
}

void Slate::process (const ProcessBlock& block) noexcept
{
    if (block.numChannels <= 0)
        return;

    for (int c = 0; c < block.numChannels; ++c)
        std::fill_n (block.channels[c], block.numSamples, 0.0f);

    float* left = block.channels[0];
    float* right = block.numChannels > 1 ? block.channels[1] : nullptr;

    if (block.allNotesOff)
        releaseAll (true, block);
    followVoiceMode (block);

    // Up to each event, then the event.
    int done = 0;
    for (const auto& message : block.midi)
    {
        const auto at = juce::jlimit (done, block.numSamples,
                                      juce::roundToInt (message.getTimeStamp() * sampleRate));
        if (at > done && right != nullptr)
            render (left + done, right + done, at - done, block);
        else if (at > done)
        {
            // Mono out: both sides into the one channel.
            std::array<float, 256> scratch {};
            for (int from = done; from < at;)
            {
                const auto n = juce::jmin ((int) scratch.size(), at - from);
                std::fill_n (scratch.begin(), n, 0.0f);
                render (left + from, scratch.data(), n, block);
                for (int s = 0; s < n; ++s)
                    left[from + s] += scratch[(size_t) s];
                from += n;
            }
        }
        done = at;
        handle (message, block);
    }

    if (done < block.numSamples)
    {
        if (right != nullptr)
            render (left + done, right + done, block.numSamples - done, block);
        else
        {
            std::array<float, 256> scratch {};
            for (int from = done; from < block.numSamples;)
            {
                const auto n = juce::jmin ((int) scratch.size(), block.numSamples - from);
                std::fill_n (scratch.begin(), n, 0.0f);
                render (left + from, scratch.data(), n, block);
                for (int s = 0; s < n; ++s)
                    left[from + s] += scratch[(size_t) s];
                from += n;
            }
        }
    }

    // Master level, slid across the block so a moving knob does not step.
    // Nothing else: 4OSC's output was its voices' sum at the master level.
    const auto targetGain = dbToLevel (block.parameters[masterLevel]);
    const auto startGain = masterGain < 0.0f ? targetGain : masterGain;
    const auto slope = (targetGain - startGain) / (float) juce::jmax (1, block.numSamples);
    for (int c = 0; c < juce::jmin (2, block.numChannels); ++c)
        for (int s = 0; s < block.numSamples; ++s)
            block.channels[c][s] *= startGain + slope * (float) (s + 1);
    masterGain = targetGain;

    // Any further channels follow the first two.
    for (int c = 2; c < block.numChannels; ++c)
        std::copy_n (block.channels[c % 2], block.numSamples, block.channels[c]);
}

} // namespace carve::kernels::slate
