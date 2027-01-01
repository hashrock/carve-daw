#pragma once

#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

struct CarveVoicebank;

// English for a UTAU singer with an ARPAsing voicebank: a bank of diphones
// named in ARPAbet, as the CMU Pronouncing Dictionary spells words. "hello"
// is hh ah l ow, and is sung from "- hh", "hh ah", "ah l", "l ow" and, with
// nothing after it, "ow -": each recording is the step from one sound into
// the next, placed where the second one starts.
//
// Where those steps go is carve-core's to say (carve-core/src/singing/
// arpasing.rs); this is what the app has of it, and of a Korean bank's
// (voice::korean), which is sung the same way.
namespace carve::voice::arpasing
{

// Whether there is something to sing for a lyric: words the pronouncing
// dictionary has, or their symbols in brackets ("[hh ah l ow]") or with stress
// digits ("hh.ah0.l.ow1"); what carries on the word before, "+" its next
// syllable and "+~" its vowel; or nothing, which sings "aa".
bool sings (const juce::String& lyric);

// One recording: the step from `previous` into `symbol`, placed with its
// preutterance point (where `symbol` starts) at anchorMs.
struct Phone
{
    juce::String previous, symbol;   // previous is "-" for the start of a phrase; symbol is "-" for its end
    double anchorMs = 0.0;
    bool holds = false;              // a "+~" note: the vowel before it, held on from its middle

    // A Korean bank's (voice::korean): the recording by its name in the
    // oto.ini, less the register's prefix and suffix. Empty for an English
    // bank's, which is found by its two sounds.
    juce::String alias = {};

    bool operator== (const Phone&) const = default;
};

// A note's recordings, with anchorMs from its start (negative: before it),
// and the ones either side of them: the last of the note straight before
// and the first of the note straight after, for where the note's own sound
// starts and ends.
struct NotePhones
{
    std::vector<Phone> phones;       // empty: the note sings nothing
    std::optional<Phone> before, after;

    bool operator== (const NotePhones&) const = default;
};

struct SungNote
{
    juce::String lyric;
    double startMs = 0.0, lengthMs = 0.0;
    bool followsOn = false;          // straight after the note before it (model::singing::followsOn)
    int midiNote = 60;               // the register a bank with a prefix.map sings it from
    int colour = 0;                  // and its voice colour (Voicebank::getColours)
};

// Every note's recordings, the notes in singing order: a Korean bank's, or as
// any English one's (null).
std::vector<NotePhones> phonesFor (const std::vector<SungNote>&, const CarveVoicebank* = nullptr);

} // namespace carve::voice::arpasing
