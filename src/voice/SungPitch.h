#pragma once

#include <cmath>
#include <optional>

#include <juce_core/juce_core.h>

// The pitch a UTAU singer sings a note at by itself: the note's own, glided
// into from the note before when it follows straight on, and a vibrato that
// waits for the note to settle and then grows in. One definition, because
// two places need the same line -- the synthesis (VoiceSynth), which sings
// it, and the piano roll, which draws it over the notes and measures a
// hand-drawn pitch (Pattern::Controller::singPitch) away from it. Had they
// each had their own, the drawn line would one day not be what was heard.
//
// Pitches are MIDI note numbers with a fraction (60.5 is a quarter tone
// above middle C); times are ms from the note's start, negative before it.
namespace carve::voice::sung
{

constexpr double vibratoDelayMs = 180.0;   // held this long before it starts
constexpr double vibratoGrowMs = 250.0;    // and this long to grow to its depth

struct Shape
{
    double midi = 60.0;
    std::optional<double> fromMidi;   // the note before, when this one follows straight on
    double glideMs = 40.0;            // the glide either side of the start (0..200)
    double vibrato = 0.0;             // 0..100: 100 is half a semitone either way
    double vibratoHz = 5.5;           // 3..8
    double snap = 0.0;                // 0..100: how far the line is pulled onto the semitones (snapped)
    double scoop = 0.0;               // 0..100: how far below it the note is come into (scoopAt)
    double overshoot = 0.0;           // 0..100: how far past it a leap lands (overshootAt)
};

// A scoop (shakuri): the note sung into from below, the way a singer reaches
// up for it. Into a note after a rest, the sound starts up to a semitone
// under and rises onto the note over its first 50..150 ms; into a note that
// follows on upwards, the glide lags as far below its path, and catches up.
// A note that follows on downwards is not scooped. In semitones, never above 0.
inline double scoopAt (const Shape& shape, double ms)
{
    const auto amount = juce::jlimit (0.0, 100.0, shape.scoop) / 100.0;

    if (amount <= 0.0)
        return 0.0;

    const auto pi = juce::MathConstants<double>::pi;
    const auto lengthMs = 50.0 + 100.0 * amount;

    if (! shape.fromMidi)
    {
        const auto u = juce::jlimit (0.0, 1.0, ms / lengthMs);
        return -amount * (0.5 + 0.5 * std::cos (pi * u));
    }

    const auto rise = shape.midi - *shape.fromMidi;

    if (rise <= 0.0)
        return 0.0;

    const auto glideMs = juce::jlimit (0.0, 200.0, shape.glideMs);
    const auto u = juce::jlimit (0.0, 1.0, (ms + glideMs) / (glideMs + lengthMs));
    return -juce::jmin (amount, rise * 0.5) * std::sin (pi * u);
}

// An overshoot: a leap lands past the note and comes back, up past it on the
// way up, down past it on the way down -- a quarter of the leap at 100, a
// semitone at most -- over the glide's second half and 150 ms after it.
inline double overshootAt (const Shape& shape, double ms)
{
    const auto amount = juce::jlimit (0.0, 100.0, shape.overshoot) / 100.0;

    if (amount <= 0.0 || ! shape.fromMidi)
        return 0.0;

    const auto leap = shape.midi - *shape.fromMidi;
    const auto size = juce::jmin (std::abs (leap) * 0.25 * amount, 1.0);
    const auto lengthMs = juce::jlimit (0.0, 200.0, shape.glideMs) + 150.0;

    if (size <= 0.0 || ms <= 0.0 || ms >= lengthMs)
        return 0.0;

    const auto bump = std::sin (juce::MathConstants<double>::pi * ms / lengthMs);
    return (leap > 0.0 ? size : -size) * bump * bump;
}

// The line without the vibrato: what a drawn pitch is measured from, so
// that drawing does not iron the vibrato out.
inline double glidedPitchAt (const Shape& shape, double ms)
{
    auto line = shape.midi;

    if (shape.fromMidi)
    {
        const auto glideMs = juce::jlimit (0.0, 200.0, shape.glideMs);
        const auto a = glideMs <= 0.0 ? (ms >= 0.0 ? 1.0 : 0.0)
                                      : juce::jlimit (0.0, 1.0, (ms + glideMs) / (2.0 * glideMs));
        const auto eased = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * a);
        line = *shape.fromMidi + (shape.midi - *shape.fromMidi) * eased;
    }

    return line + scoopAt (shape, ms) + overshootAt (shape, ms);
}

// The vibrato alone, in semitones.
inline double vibratoAt (const Shape& shape, double ms)
{
    const auto depth = juce::jlimit (0.0, 100.0, shape.vibrato) * 0.005;   // semitones at its widest
    const auto held = ms - vibratoDelayMs;

    if (depth <= 0.0 || held <= 0.0)
        return 0.0;

    const auto grown = juce::jmin (1.0, held / vibratoGrowMs);
    const auto hz = juce::jlimit (3.0, 8.0, shape.vibratoHz);
    return depth * grown * std::sin (juce::MathConstants<double>::twoPi * hz * held / 1000.0);
}

inline double pitchAt (const Shape& shape, double ms)
{
    return glidedPitchAt (shape, ms) + vibratoAt (shape, ms);
}

// The line pulled `snap` (0..100) of the way onto the nearest semitone, as a
// hard-tuned voice's is: at 100 a glide is a staircase, the pitch jumping
// from one semitone to the next -- the "kero kero" voice -- and a vibrato,
// never wider than half a semitone, is ironed flat.
// Applied last, to what is sung: drawn pitch and the recording's own wobble
// (Modulation) included.
inline double snapped (double midi, double snap)
{
    const auto amount = juce::jlimit (0.0, 100.0, snap) / 100.0;
    return midi + (std::round (midi) - midi) * amount;
}

inline double midiForHz (double hz)  { return 69.0 + 12.0 * std::log2 (hz / 440.0); }

} // namespace carve::voice::sung
