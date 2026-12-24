#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

#include "Singing.h"
#include "SongModel.h"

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
// An OpenUtau project (.ustx) is read into the same thing, one for each of its
// tracks (parseProject, UstxImport.cpp).
//
// Not read: Modulation, Flags, Envelope, StartPoint, and the old Mode1 pitch
// (PitchBend=) -- counted, so the importer can say so (app::describeUstLeftOut).
// Only on the notes where they say something: UTAU writes Modulation=0 on every
// note, and its crossfade buttons write an Envelope on every note that does no
// more than the overlaps do (EnvelopeShape, UstImport.cpp).
namespace carve::voice::ust
{

inline const char* const fileWildcard = "*.ust";
inline const char* const projectWildcard = "*.ustx";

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
        int preutterDelta = 0, overlapDelta = 0;   // ms away from the oto.ini's: how a .ustx says it
        std::vector<PitchPoint> pitchPoints;  // empty: none of its own
        std::optional<Vibrato> vibrato;
    };

    std::vector<Note> notes;
    // A .ustx's drawn pitch (OpenUtau's PITD), over the whole track and on top
    // of what the notes say: beats and semitones, in beat order, a straight
    // line between two and none before the first or after the last.
    std::vector<std::pair<double, double>> pitchDeviation;
    double deviationAt (double beat) const;

    // A .ustx's drawn dynamics (OpenUtau's DYN), the same way: beats and dB,
    // at 0 dB either side of each part's curve. It is the pattern's own
    // (Pattern::Controller::singDynamics) in all but the units, and at the
    // bottom: OpenUtau's -24 dB is silence, ours is -24 dB.
    std::vector<std::pair<double, double>> dynamics;

    double lengthBeats = 0.0;
    juce::String name;                        // ProjectName, or the file's

    // The voicebank it was written for, as the file says it: a path on its
    // maker's machine (voice/SingerMatch.h). A .ust's VoiceDir, a .ustx
    // track's singer; empty for none.
    juce::String singer;

    // The tempo, and where it changes (beats, BPM), first at beat 0.
    std::vector<std::pair<double, double>> tempos;
    double getTempo() const  { return tempos.empty() ? 120.0 : tempos.front().second; }

    double msAt (double beat) const;
    double beatAt (double ms) const;

    // What was left out, for the importer to say.
    int numRests = 0, numWithFlags = 0, numWithModulation = 0, numWithMode1Pitch = 0;
    int numWithEnvelope = 0, numWithStartPoint = 0;
};

// The text of a .ust (Shift_JIS or UTF-8, as the voicebank files are).
// Nothing for text that holds no notes.
std::optional<ImportedUst> parse (const juce::String& text);
std::optional<ImportedUst> readFile (const juce::File&);

// An OpenUtau project: its tracks that have notes, each with the project's
// tempo changes in it, and its time signatures (beats, numerator,
// denominator), first at beat 0.
//
// The tempo is what `tempos:` says; the `bpm:` at the top of the file is only
// where older versions kept it, and newer ones leave it at 120 whatever the
// song's. Muted tracks come in like the rest: a mute is how their maker last
// listened, not what the song is.
struct ImportedProject
{
    struct Signature
    {
        double beat = 0.0;
        int numerator = 4, denominator = 4;
    };

    std::vector<ImportedUst> tracks;
    std::vector<Signature> signatures;
};

// Nothing for text that is no project, or holds no notes.
std::optional<ImportedProject> parseProject (const juce::String& text);

// The same part under other tempo changes, every note where it was in
// seconds: how a part at another tempo than the song's joins it.
ImportedUst withTempos (const ImportedUst&, const std::vector<std::pair<double, double>>& tempos);

using OtoTiming = std::function<std::optional<std::pair<double, double>> (const juce::String& lyric,
                                                                         const juce::String& previousLyric, int pitch)>;

// From a voicebank's oto.ini; unset for a folder that is not one.
OtoTiming otoTimingOf (const juce::File& voicebankFolder);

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
    OtoTiming otoTiming;
};

struct ApplyResult
{
    int numNotes = 0, numWithPitch = 0, numWithVibrato = 0, numWithTiming = 0;
    bool hasDynamics = false;
};

// Replaces the pattern's notes and its drawn pitch with the UST's, and its
// drawn dynamics where the UST has any (only a .ustx does). The
// pattern grows to whole bars to hold it, and never shrinks.
ApplyResult applyToPattern (const ImportedUst&, model::Pattern&, const ApplyOptions&, juce::UndoManager*);

// Whether any note states a preutterance or an overlap of its own, which only
// a voicebank's oto.ini can turn into the pattern's offsets.
bool needsOtoTiming (const ImportedUst&);

// Writes those offsets into the pattern the UST was applied to, once there is
// a voicebank to read them against. A note that has been moved, or given
// another lyric, since is left as it is.
int applyTiming (const ImportedUst&, model::Pattern&, const OtoTiming&, juce::UndoManager*);

// The UST's line on one of its notes, at ms from the note's start: the
// pitch points (semitones from the note), and the vibrato. For the tests.
double pitchOffsetAt (const ImportedUst::Note&, double ms);
double vibratoAt (const ImportedUst::Note&, double lengthMs, double ms);

} // namespace carve::voice::ust
