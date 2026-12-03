#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

#include "model/Singing.h"
#include "model/SongModel.h"

// A UTAU sequence (.ust) read into a UTAU singer's pattern: the notes and
// their lyrics, and as much of how they were tuned as Carve has a place for.
//
//   Length, NoteNum, Lyric   the note; "R" (or nothing) is a rest
//   Intensity                its velocity (100 = as recorded)
//   Velocity                 UTAU's consonant velocity: the note's consonant
//                            length (Note::SingParam::consonant, the other
//                            way up)
//   PreUtterance, VoiceOverlap
//                            the note's preutterance and overlap offsets,
//                            against what the voicebank's oto.ini says --
//                            only when the voicebank is at hand to ask
//   PBS, PBW, PBY, PBM       the Mode2 pitch: what the note's line is, drawn
//   VBR                      its vibrato, drawn the same way (exactly as
//                            UTAU shapes it, which the voice's own vibrato
//                            does not), with the note's own vibrato off
//   Tempo                    for turning the pitch's milliseconds into beats
//
// The pitch goes in as a drawn pitch (Pattern::Controller::singPitch): the
// UST's line, less the line the singer would sing by itself. A note with no
// pitch of its own in the file keeps the singer's own line, glides and all --
// a UST without any pitch data sings as Carve would, not with UTAU's flat
// steps.
//
// Not read: Modulation, Flags, Envelope, StartPoint, and the old Mode1 pitch
// (PitchBend=) -- counted, so the importer can say so.
namespace carve::voice::ust
{

inline const char* const fileWildcard = "*.ust";

struct ImportedUst
{
    // A point of a note's Mode2 pitch: ms from the note's start, semitones
    // from its own pitch, and how the line leaves it for the next point.
    struct PitchPoint
    {
        double ms = 0.0, semitones = 0.0;
        char shape = 0;    // 0 = S-curve (UTAU's default), 's' straight, 'r' and 'j' its two halves
    };

    // VBR: length (% of the note, at its end), cycle (ms), depth (cents),
    // fade in and out (% of the vibrato), phase (% of a cycle), height (% of
    // the depth).
    struct Vibrato
    {
        double lengthPercent = 0.0, cycleMs = 180.0, depthCents = 0.0;
        double fadeInPercent = 0.0, fadeOutPercent = 0.0, phasePercent = 0.0, heightPercent = 0.0;
    };

    struct Note
    {
        double start = 0.0, length = 0.0;     // beats
        int pitch = 60;
        int velocity = 100;
        juce::String lyric;
        int consonant = 0;                    // Note::SingParam::consonant
        std::optional<double> preutterMs, overlapMs;
        std::vector<PitchPoint> pitchPoints;  // empty: none of its own
        std::optional<Vibrato> vibrato;
    };

    std::vector<Note> notes;
    double lengthBeats = 0.0;
    juce::String name;                        // ProjectName, or the file's

    // The tempo, and where it changes (beats, BPM), first at beat 0.
    std::vector<std::pair<double, double>> tempos;
    double getTempo() const  { return tempos.empty() ? 120.0 : tempos.front().second; }

    double msAt (double beat) const;
    double beatAt (double ms) const;

    // What was left out, for the importer to say.
    int numRests = 0, numWithFlags = 0, numWithModulation = 0, numWithMode1Pitch = 0;
};

// The text of a .ust (Shift_JIS or UTF-8, as the voicebank files are).
// Nothing for text that holds no notes.
std::optional<ImportedUst> parse (const juce::String& text);
std::optional<ImportedUst> readFile (const juce::File&);

struct ApplyOptions
{
    // The singer's own line, which the UST's pitch is drawn against: its
    // voice, and the song's tempo, which is what it is sung at.
    model::singing::LineVoice voice;
    double songMsPerBeat = 500.0;
    double beatsPerBar = 4.0;

    // The oto.ini's preutterance and overlap (ms) for a lyric, sung after
    // `previousLyric` (empty at the start of a phrase) on `pitch`; unset, or
    // nothing back, and the UST's own are not read.
    std::function<std::optional<std::pair<double, double>> (const juce::String& lyric,
                                                             const juce::String& previousLyric, int pitch)> otoTiming;
};

struct ApplyResult
{
    int numNotes = 0, numWithPitch = 0, numWithVibrato = 0, numWithTiming = 0;
};

// Replaces the pattern's notes and its drawn pitch with the UST's. The
// pattern grows to whole bars to hold it, and never shrinks.
ApplyResult applyToPattern (const ImportedUst&, model::Pattern&, const ApplyOptions&, juce::UndoManager*);

// The UST's line on one of its notes, at ms from the note's start: the
// pitch points (semitones from the note), and the vibrato. For the tests.
double pitchOffsetAt (const ImportedUst::Note&, double ms);
double vibratoAt (const ImportedUst::Note&, double lengthMs, double ms);

} // namespace carve::voice::ust
