#pragma once

#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

#include "Arpasing.h"
#include "Voicebank.h"

// Where a UTAU singer's recordings sit around one of its notes: which oto.ini
// entries sing it, where each one's sound starts and ends, where its
// consonant gives way to its vowel, and how it overlaps the sound before.
// One definition, used by the singer (UtauPlugin), which synthesises and
// triggers the parts where this says, and by the piano roll's phoneme band,
// which draws them -- so what is drawn is what is sung.
//
// Times are in ms from the note's start; negative is before it.
namespace carve::voice::utau
{

// A note's own adjustments (model::Note::SingParam's consonant, preutter and
// overlap): needed for the note itself and for the one before it, whose
// sound ends under this one's head.
struct Timing
{
    int consonant = 0;                   // -100..100: the consonant 0.5x..2x as long
    int preutterMs = 0, overlapMs = 0;   // added to the oto.ini's

    bool operator== (const Timing&) const = default;
};

struct NoteInput
{
    juce::String lyric;                  // empty: Note::getDefaultLyric()
    int pitch = 60;
    double lengthMs = 500.0;
    Timing timing;

    bool hasPrevious = false;            // a note straight before
    juce::String previousLyric;
    double previousLengthMs = 0.0;

    bool hasNext = false;                // a note straight after
    juce::String nextLyric;
    int nextPitch = 60;
    double nextStartMs = 0.0;
    Timing nextTiming;

    // For an ARPAsing bank, the note's recordings as arpasing::phonesFor
    // places them -- which takes the place of the lyrics above. The note's
    // own timing adjusts the first; the consonant's length, all of them.
    std::optional<arpasing::NotePhones> phones;
};

// One recording, placed.
struct Part
{
    OtoEntry entry;                      // as the oto.ini has it
    double stretch = 1.0;                // the consonant's (UTAU's consonant velocity)

    // The preutterance as the note asks for it (stretched, with the note's
    // offset), in the recording's time: where in the recording the anchor
    // falls before any shortening.
    double askedPreutterMs = 0.0;

    double anchorMs = 0.0;               // the preutterance point: the note's start, or a VC's consonant
    double preutterMs = 0.0;             // as sung, after UTAU's at-most-half rule
    double overlapMs = 0.0;
    double endMs = 0.0;                  // where its sound stops
    double fadeInMs = 0.0, fadeOutMs = 0.0;

    double startMs() const     { return anchorMs - preutterMs; }

    // Where its consonant (the oto.ini's fixed part) ends and the vowel,
    // which is stretched to fill the note, begins.
    double consonantEndMs() const;
};

struct Layout
{
    std::optional<Part> main;            // nothing: the bank cannot sing the lyric
    std::optional<Part> vc;              // a CVVC bank's VC into the next note's consonant
    std::vector<Part> more;              // an ARPAsing bank's: the note's recordings after main
};

// The lyric a note sings: its own, or the default for one left blank.
juce::String lyricOrDefault (const juce::String&);

Layout layoutNote (const Voicebank&, const NoteInput&);

// A note left to fade with nothing after it does so over this long, at most
// half the note; one with nothing before it fades in over attackMs.
constexpr double releaseMs = 30.0;
constexpr double attackMs = 5.0;

} // namespace carve::voice::utau
