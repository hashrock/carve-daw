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
    double overshoot = 0.0;           // 0..100: how far past it a leap lands, and how far it dips first (overshootAt, preparationAt)
    double scoop = 0.0;               // 0..100: how deep a high, long note is scooped into (scoopAt)

    // What is around the note, for what depends on it; unknown leaves each
    // out. Its length (ms); the notes either side, whether or not they
    // follow on; and, when the next one follows on, where its line takes
    // over from this one's (ms from this note's start).
    double lengthMs = 0.0;
    std::optional<double> beforeMidi, afterMidi;
    std::optional<double> handoverMs;
};

// The numbers below are from measurements of singers where there are any:
//
//   Saitou et al. (Interspeech 2004; Speech Communication 2005) model a
//   sung F0 as the score's steps through a damped second-order system:
//   past the note after a leap (overshoot) and away from it just before
//   (preparation), overshoot mattering most to how natural it sounds.
//   Saitou & Goto (Interspeech 2009) measured professionals' overshoot at
//   11% of the leap, settled in 126 ms, and their preparation at 10%,
//   119 ms.
//   Xu & Sun (JASA 2002): the fastest a pitch change can be made is
//   89.6 + 8.7 d ms up and 100.4 + 5.8 d ms down (d semitones) -- the two
//   nearly alike; a big leap up only a little slower.
//   Yamamoto et al. (IPSJ MUS 2021; ISMIR 2022): scooping (shakuri) is the
//   commonest technique in J-pop, on notes higher than their neighbours,
//   long, and high in the song; ~0.24 s. Vibrato is
//   shallower and faster on high notes, shallower and slower when long.
//   Vibrato speeds up towards a note's end (Prame, 1990s), and a step up
//   leaves it on the vibrato's rise (d'Alessandro & Castellengo 1991).

// A step down is sung a little lighter than a step up: a voice reaches up
// for a note and drops onto one. Down, the glide takes this share of its
// time and the overshoot this share of its size; there is no preparation.
constexpr double downwardGlideShare = 0.9, downwardOvershootShare = 0.4;

constexpr double overshootShare = 0.14;      // of the leap, at 100 (a semitone at most)
// The dip before a step up, ending as the glide starts: half what Saitou &
// Goto measured (10%, ~120 ms), which on a drawn line reads as the pitch
// sagging before the leap rather than as a run-up to it.
constexpr double preparationShare = 0.05;    // of the leap up, at 100
constexpr double preparationMs = 80.0;
constexpr double vibratoHandoverMs = 80.0;   // the vibrato fades out over this, into the next note's line
// The scoop: deep and quick, the idol-pop flick up into a note, rather than
// the 0.24 s measured on J-pop singers copying songs -- slow and shallow,
// that sounded out of tune on a synthetic voice rather than sung into.
constexpr double scoopMs = 80.0;
constexpr double scoopMaxSemitones = 1.2;
constexpr double ornamentMinLengthMs = 300.0; // a shorter note has no room for a scoop

// The glide into the note as sung, either side of its start (ms): a little
// shorter on the way down.
inline double glideMsOf (const Shape& shape)
{
    const auto glideMs = juce::jlimit (0.0, 200.0, shape.glideMs);
    return shape.fromMidi && shape.midi < *shape.fromMidi ? glideMs * downwardGlideShare : glideMs;
}

inline bool preparesFor (const Shape& shape)
{
    return shape.fromMidi && shape.midi > *shape.fromMidi && shape.overshoot > 0.0;
}

// How long before its start a note's line takes over from the one before:
// its glide, and the dip before a step up.
inline double leadMsOf (const Shape& shape)
{
    return glideMsOf (shape) + (preparesFor (shape) ? preparationMs : 0.0);
}

// How deep a scoop the note has (semitones, 0 for none): only a note long
// enough, higher than the note before it and not lower than the one after.
inline double scoopDepthOf (const Shape& shape)
{
    const auto amount = juce::jlimit (0.0, 100.0, shape.scoop) / 100.0;

    if (amount <= 0.0 || shape.lengthMs < ornamentMinLengthMs || ! shape.beforeMidi || shape.midi <= *shape.beforeMidi
        || (shape.afterMidi && *shape.afterMidi > shape.midi))
        return 0.0;

    const auto depth = amount * scoopMaxSemitones;

    // Followed on from below: no deeper than half the step.
    return shape.fromMidi ? juce::jmin (depth, (shape.midi - *shape.fromMidi) * 0.5) : depth;
}

// The overshoot: a leap lands past the note and springs back, up past it on
// the way up and (smaller) down past it on the way down. It peaks 25 ms
// after the glide arrives and is settled as long again later. A scooped
// note reaches up from below instead, and overshoots that much less.
inline double overshootAt (const Shape& shape, double ms)
{
    const auto amount = juce::jlimit (0.0, 100.0, shape.overshoot) / 100.0;

    if (amount <= 0.0 || ! shape.fromMidi)
        return 0.0;

    const auto leap = shape.midi - *shape.fromMidi;
    const auto share = leap < 0.0 ? downwardOvershootShare : 1.0 - juce::jlimit (0.0, 100.0, shape.scoop) / 100.0 * (scoopDepthOf (shape) > 0.0 ? 1.0 : 0.0);
    const auto size = juce::jmin (std::abs (leap) * overshootShare * amount, 1.0) * share;
    const auto lengthMs = 2.0 * (glideMsOf (shape) + 25.0);

    if (size <= 0.0 || ms <= 0.0 || ms >= lengthMs)
        return 0.0;

    const auto bump = std::sin (juce::MathConstants<double>::pi * ms / lengthMs);
    return (leap > 0.0 ? size : -size) * bump * bump;
}

// The preparation: before a step up the voice first dips away from it, and
// comes back up into the glide. With the overshoot, the same movement.
inline double preparationAt (const Shape& shape, double ms)
{
    if (! preparesFor (shape))
        return 0.0;

    const auto amount = juce::jlimit (0.0, 100.0, shape.overshoot) / 100.0;
    const auto size = juce::jmin ((shape.midi - *shape.fromMidi) * preparationShare * amount, 0.6);
    const auto glideMs = glideMsOf (shape);
    const auto from = -glideMs - preparationMs, to = -glideMs + 20.0;

    if (ms <= from || ms >= to)
        return 0.0;

    const auto bump = std::sin (juce::MathConstants<double>::pi * (ms - from) / (to - from));
    return -size * bump * bump;
}

// The scoop (shakuri): a high, long note reached for from below. After a
// rest it starts under the note and rises onto it; followed on from below,
// its glide lags beneath its path and catches up.
inline double scoopAt (const Shape& shape, double ms)
{
    const auto depth = scoopDepthOf (shape);

    if (depth <= 0.0)
        return 0.0;

    const auto pi = juce::MathConstants<double>::pi;

    if (! shape.fromMidi)
    {
        // A little ahead of the note, as singers do; flicked up fast and
        // landing softly.
        const auto u = juce::jlimit (0.0, 1.0, (ms + 20.0) / scoopMs);
        return -depth * (1.0 - u) * (1.0 - u);
    }

    const auto glideMs = glideMsOf (shape);
    const auto u = juce::jlimit (0.0, 1.0, (ms + glideMs) / (glideMs + scoopMs));
    return -depth * std::sin (pi * u);
}

// The line without the vibrato: what a drawn pitch is measured from, so
// that drawing does not iron the vibrato out.
inline double glidedPitchAt (const Shape& shape, double ms)
{
    auto line = shape.midi;

    if (shape.fromMidi)
    {
        const auto glideMs = glideMsOf (shape);
        const auto a = glideMs <= 0.0 ? (ms >= 0.0 ? 1.0 : 0.0)
                                      : juce::jlimit (0.0, 1.0, (ms + glideMs) / (2.0 * glideMs));
        const auto eased = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * a);
        line = *shape.fromMidi + (shape.midi - *shape.fromMidi) * eased;
    }

    return line + preparationAt (shape, ms) + overshootAt (shape, ms) + scoopAt (shape, ms);
}

// The vibrato alone, in semitones. Its depth and speed as set, for a note
// around the middle of a voice and a second long: shallower and faster
// higher up, shallower and slower held longer, and quickening by up to 12%
// over a note's last 400 ms. Into a step up, its speed is evened so that
// the line is on the vibrato's rise as the next note's takes over; into any
// next note, it fades out as that one's line takes over.
inline double vibratoAt (const Shape& shape, double ms)
{
    auto depth = juce::jlimit (0.0, 100.0, shape.vibrato) * 0.005;   // semitones at its widest
    const auto held = ms - vibratoDelayMs;

    if (depth <= 0.0 || held <= 0.0)
        return 0.0;

    auto hz = juce::jlimit (3.0, 8.0, shape.vibratoHz);
    const auto above = shape.midi - 65.0;
    depth *= juce::jlimit (0.8, 1.2, 1.0 - 0.01 * above);
    hz *= juce::jlimit (0.92, 1.08, 1.0 + 0.004 * above);

    if (shape.lengthMs > 0.0)
    {
        const auto seconds = shape.lengthMs / 1000.0;
        depth *= juce::jlimit (0.85, 1.1, 1.1 - 0.1 * seconds);
        hz *= juce::jlimit (0.94, 1.03, 1.03 - 0.03 * seconds);
    }

    // Cycles gone by a held time, the quickening counted in.
    constexpr double quickenMs = 400.0, quickenShare = 0.12;
    const auto endHeld = shape.lengthMs > 0.0 ? shape.lengthMs - vibratoDelayMs : -1.0;

    auto cyclesAt = [&] (double h, double rate)
    {
        auto extra = 0.0;

        if (endHeld > 0.0)
        {
            const auto from = endHeld - quickenMs;

            if (h > from)
            {
                const auto inside = juce::jmin (h, endHeld) - from;
                extra = quickenShare * (inside * inside / (2.0 * quickenMs) + juce::jmax (0.0, h - endHeld));
            }
        }

        return rate * (h + extra) / 1000.0;
    };

    if (shape.handoverMs && shape.afterMidi && *shape.afterMidi > shape.midi)
    {
        const auto atHandover = cyclesAt (*shape.handoverMs - vibratoDelayMs, hz);
        const auto whole = std::round (atHandover);

        if (atHandover > 1.0 && whole >= 1.0)
            hz *= juce::jlimit (0.85, 1.15, whole / atHandover);
    }

    // Out to nothing where the next note's line takes over, so the two meet
    // without a step whatever the phase.
    if (shape.handoverMs)
        depth *= juce::jlimit (0.0, 1.0, (*shape.handoverMs - ms) / vibratoHandoverMs);

    const auto grown = juce::jmin (1.0, held / vibratoGrowMs);
    return depth * grown * std::sin (juce::MathConstants<double>::twoPi * cyclesAt (held, hz));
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
