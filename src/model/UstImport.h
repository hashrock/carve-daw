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
//   StartPoint               UTAU's STP, how much of the sound's head is left
//                            out: added to both of those offsets, which puts
//                            the consonant and the end of the crossfade where
//                            UTAU has them. What UTAU leaves out is still sung,
//                            under the crossfade
//   PBS, PBW, PBY, PBM       the Mode2 pitch: what the note's line is, drawn
//   PitchBend, PBStart       the old Mode1 pitch, on a note with no Mode2 one:
//                            cents from the note's own, one every five ticks.
//                            All 0, which UTAU writes on a note nobody drew
//                            on, is no pitch of its own
//   VBR                      its vibrato, drawn the same way (exactly as
//                            UTAU shapes it, which the voice's own vibrato
//                            does not), with the note's own vibrato off
//   Envelope                 the pattern's drawn dynamics (singDynamics), on the
//                            notes where it does more than the crossfades the
//                            singer makes by itself: UTAU's buttons write one
//                            of those on every note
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
// Not read: Modulation, Flags, and a StartPoint further in than those offsets
// go -- counted, so the importer can say so (app::describeUstLeftOut). Only on
// the notes where they say something: UTAU writes Modulation=0 on every note.
namespace carve::voice::ust
{

inline const char* const fileWildcard = "*.ust";
inline const char* const projectWildcard = "*.ustx";

struct ImportedUst
{
    // A point of a note's pitch: ms from the note's start, semitones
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

    // Envelope=p1,p2,p3,v1,v2,v3,v4,%,p4,p5,v5: ms, and gains (1 = 100%), over
    // the note's whole sound, preutterance and all. p1 is from its start and p2
    // from p1; p4 back from its end and p3 back from p4; p5, a point in the
    // middle that not every file has, from p2.
    struct Envelope
    {
        double p1 = 0.0, p2 = 0.0, p3 = 0.0, p4 = 0.0, p5 = 0.0;
        double v1 = 0.0, v2 = 1.0, v3 = 1.0, v4 = 0.0;
        std::optional<double> v5;

        // Whether its two ends are drawn, or are only the crossfades with the
        // notes either side, which the singer makes by itself.
        bool drawsFadeIn = false, drawsFadeOut = false;
    };

    struct Note
    {
        double start = 0.0, length = 0.0;     // beats
        int pitch = 60;
        int velocity = 100;
        juce::String lyric;
        int consonant = 0;                    // Note::SingParam::consonant
        std::optional<double> preutterMs, overlapMs;
        double startPointMs = 0.0;            // StartPoint; 0 for one too far in to read
        int preutterDelta = 0, overlapDelta = 0;   // ms away from the oto.ini's: how a .ustx says it
        juce::String colour;                  // a .ustx's voice colour; empty for the singer's own
        std::vector<PitchPoint> pitchPoints;  // empty: none of its own
        std::optional<Vibrato> vibrato;
        std::optional<Envelope> envelope;     // only one that does more than the crossfades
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

    // What was left out, for the importer to say. The envelope is a .ustx's
    // (attack and decay): a .ust's is read.
    int numRests = 0, numWithFlags = 0, numWithModulation = 0;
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
OtoTiming otoTimingOf (const juce::File& voicebankFolder, const juce::String& voiceColour = {});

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
// drawn dynamics where the UST has any (a .ustx's curve, a .ust's envelopes).
// An envelope starts with the note's sound, which is its preutterance before
// the note: with neither the file nor a voicebank to say how long that is, it
// is drawn from the note's start. The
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
