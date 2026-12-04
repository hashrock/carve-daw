#pragma once

#include <optional>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Voicebank.h"

namespace carve::voice
{

// One sung note, the way UTAU's resampler makes it: a stretch of a recording
// (an oto.ini entry) re-pitched and re-timed with the WORLD vocoder, which
// moves the pitch and length without moving the formants -- the voice keeps
// sounding like the singer an octave away from where it was recorded.
//
// The output starts where the note's sound starts: preutterMs before the note
// itself, the consonant sounding ahead of the beat as a singer's does.
struct NoteRender
{
    OtoEntry entry;

    // Possibly shortened from the entry's own (see UtauPlugin's scaling for a
    // note that follows a short one); the recording is entered later by the
    // difference, so the note still begins at the same point of it.
    double preutterMs = 0.0;

    // How much longer the consonant -- the part of the recording up to
    // entry.consonantMs -- is sung than it was recorded: 2 twice as long, 0.5
    // half. UTAU's consonant velocity. preutterMs is in the output's time,
    // so already stretched; entry.preutterMs is in the recording's.
    double consonantStretch = 1.0;

    double lengthMs = 0.0;      // the whole output, preutterance included
    double targetHz = 440.0;
    std::optional<double> fromHz;   // the note before's pitch, when it leads straight in

    float gain = 1.0f;
    double fadeInMs = 0.0;      // over the previous note's tail: this one's overlap
    double fadeOutMs = 0.0;     // under the next note's head: its overlap

    // The voice's colouring (model::Generator::VoiceStyle, same ranges). The
    // defaults change nothing.
    double gender = 0.0, breath = 50.0, brightness = 0.0, modulation = 0.0;

    // How far the recording is brought to one level, 0..100: the level of
    // its loudest 50 ms moved that far (in dB) to normalizeTargetDb. Banks record some sounds far
    // quieter than others, and UTAU's resamplers even them out a note at a
    // time (their P flag, 86 by default); so does this.
    double normalize = 0.0;
    static constexpr double normalizeTargetDb = -16.0, normalizeMaxBoostDb = 18.0, normalizeMaxCutDb = 12.0;

    // How the pitch moves: a vibrato that grows in once the note is held
    // (depth 0..100, rate in Hz), and how long the glide from the note before
    // takes either side of this one's start.
    double vibrato = 0.0, vibratoRate = 5.5, portamentoMs = 40.0;

    // How far what is sung is pulled onto the semitones, 0..100
    // (voice::sung::snapped): 100 the hard-tuned "kero kero" voice.
    double snap = 0.0;

    // The line's ornaments (voice::sung): how far past it a leap lands and
    // how far it dips first, how deep a scoop into it, 0..100; and what they depend on: the note's
    // length and the notes either side.
    double overshoot = 0.0, scoop = 0.0;
    double noteLengthMs = 0.0;
    std::optional<double> beforeMidi, afterMidi;

    // Where the output's preutterance point falls, in ms from the note's
    // own start: 0 for the note's sound, later for a part sung inside the
    // note -- a CVVC bank's VC, which takes the vowel into the next note's
    // consonant. The glide and vibrato are timed from the note's start.
    double anchorMs = 0.0;

    // For such a part: the next note, which the line glides into across
    // its start (nextStartMs from this note's start) as the next note's own
    // sound does, so the two meet on the same pitch.
    std::optional<double> nextHz;
    double nextStartMs = 0.0, nextGlideMs = 40.0;

    // The pitch drawn by hand away from that (Pattern::Controller::singPitch),
    // in cents, every pitchStepMs from the start of the output. Empty for
    // none; past its end, none.
    std::vector<float> pitchCents;
    static constexpr double pitchStepMs = 5.0;
};

struct RenderedNote
{
    juce::AudioBuffer<float> audio;   // mono
    double sampleRate = 44100.0;
};

// Synthesises a note. Reads and analyses the recording on the calling thread
// -- the analysis of a recent stretch is kept, so the same syllable sung
// again only costs the synthesis. Nothing, with the reason in `error`, when
// the recording cannot be read.
std::optional<RenderedNote> renderNote (const NoteRender&, juce::String& error);

// What the kept analyses (see renderNote) hold right now, and how much they
// may; and how many notes found theirs kept, and how many had to analyse.
// For measuring.
struct AnalysisCacheStats
{
    size_t entries = 0, frames = 0, bytes = 0, budget = 0;
    size_t hits = 0, misses = 0;
};

AnalysisCacheStats getAnalysisCacheStats();

// How many bytes of analyses are kept, the oldest let go first (the newest
// is kept whatever its size). 0 for the default: 80 MB, 40 MB on iOS. Only
// the speed of a re-render depends on it, never what is sung.
void setAnalysisCacheBudget (size_t bytes);

// Lets every kept analysis go, and zeroes the counts: for tests.
void clearAnalysisCache();

// The recording an entry names, as it was recorded: from offset to cutoff,
// mono, untouched -- for playing notes live, where WORLD is too slow to wait
// for. Also its pitch, for the live notes to be transposed from.
struct RawSample
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    double hz = 0.0;                 // its median voiced pitch; 0 if none was found
    double startMs = 0.0;            // where the vowel can be held from (after the consonant)
};

std::optional<RawSample> readRawSample (const OtoEntry&, juce::String& error);

inline double hzForMidiNote (double note)  { return 440.0 * std::pow (2.0, (note - 69.0) / 12.0); }

} // namespace carve::voice
