#pragma once

#include <limits>
#include <optional>

#include <carve_singing.h>

// The pitch a UTAU singer sings a note at by itself: the note's own, glided
// into from the note before when it follows straight on, and a vibrato that
// waits for the note to settle and then grows in. One definition, carve-core's
// (carve-core/src/singing/pitch.rs), because two places need the same line --
// the synthesis, which sings it, and the piano roll, which draws it over the
// notes and measures a hand-drawn pitch (Pattern::Controller::singPitch) away
// from it. Had they each had their own, the drawn line would one day not be
// what was heard.
//
// Pitches are MIDI note numbers with a fraction (60.5 is a quarter tone
// above middle C); times are ms from the note's start, negative before it.
namespace carve::voice::sung
{

struct Shape
{
    double midi = 60.0;
    std::optional<double> fromMidi;   // the note before, when this one follows straight on
    double glideMs = 40.0;            // the glide either side of the start (0..200)
    double vibrato = 0.0;             // 0..100: 100 is half a semitone either way
    double vibratoHz = 5.5;           // 3..8
    double snap = 0.0;                // 0..100: how far the line is pulled onto the semitones (snapped)
    double overshoot = 0.0;           // 0..100: how far past it a leap lands, and how far it dips first
    double scoop = 0.0;               // 0..100: how deep a high, long note is scooped into

    // What is around the note, for what depends on it; unknown leaves each
    // out. Its length (ms); the notes either side, whether or not they
    // follow on; and, when the next one follows on, where its line takes
    // over from this one's (ms from this note's start).
    double lengthMs = 0.0;
    std::optional<double> beforeMidi, afterMidi;
    std::optional<double> handoverMs;
};

// The shape as carve-core takes it: NaN for what there is none of.
inline CarveSungShape toCore (const Shape& s)
{
    constexpr auto none = std::numeric_limits<double>::quiet_NaN();
    return { s.midi, s.fromMidi.value_or (none), s.glideMs, s.vibrato, s.vibratoHz, s.overshoot, s.scoop,
             s.lengthMs, s.beforeMidi.value_or (none), s.afterMidi.value_or (none), s.handoverMs.value_or (none) };
}

// How long before its start a note's line takes over from the one before:
// its glide, and the dip before a step up.
inline double leadMsOf (const Shape& shape)  { return carve_sung_lead_ms (toCore (shape)); }

inline double pitchAt (const Shape& shape, double ms)  { return carve_sung_pitch_at (toCore (shape), ms, true); }

// The line without the vibrato: what a drawn pitch is measured from, so
// that drawing does not iron the vibrato out.
inline double glidedPitchAt (const Shape& shape, double ms)  { return carve_sung_pitch_at (toCore (shape), ms, false); }

// The line pulled `snap` (0..100) of the way onto the nearest semitone, as a
// hard-tuned voice's is: at 100 the "kero kero" voice, a staircase.
inline double snapped (double midi, double snap)  { return carve_sung_snapped (midi, snap); }

inline double midiForHz (double hz)  { return carve_sung_midi_for_hz (hz); }

} // namespace carve::voice::sung
