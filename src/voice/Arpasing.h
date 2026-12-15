#pragma once

#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

// English for a UTAU singer with an ARPAsing voicebank: a bank of diphones
// named in ARPAbet, as the CMU Pronouncing Dictionary spells words. "hello"
// is hh ah l ow, and is sung from "- hh", "hh ah", "ah l", "l ow" and, with
// nothing after it, "ow -": each recording is the step from one sound into
// the next, placed where the second one starts.
//
// This is where those steps go, as OpenUtau's ARPAsing phonemizer places
// them: a word's first vowel on its note's start and the consonants before it
// ahead of the note, a step each; a word of more syllables spread over the
// "+" notes after it, a syllable each; the consonants between two vowels
// before the second, taking at most half the time between them.
namespace carve::voice::arpasing
{

// The symbols a lyric sings, in ARPAbet without stress ("hh ah l ow"), as
// english::pronounce reads it: words looked up in the pronouncing
// dictionary, or the symbols themselves, in brackets ("[hh ah l ow]") or with
// stress digits ("hh.ah0.l.ow1"). Empty for a lyric with any word the
// dictionary does not have; "aa" for one left blank.
juce::StringArray symbolsOf (const juce::String& lyric);

// english::isVowel, isSymbol and isExtender, for juce::String.
bool isVowel (const juce::String& symbol);
bool isSymbol (const juce::String& symbol);   // any ARPAbet sound, vowel or consonant

// What a note's lyric is to a word: the word itself; "+", the word's next
// syllable; "+~" or "+*", its vowel held on (english::shareOut). Anything
// else -- a word the dictionary does not have -- is not sung, and a lyric
// left blank sings "aa".
bool isExtender (const juce::String& lyric);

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
};

// A recording on the timeline the notes are on, and the note it is part of.
struct PlacedPhone
{
    Phone phone;                     // anchorMs is set by giveToNotes
    size_t owner = 0;
    double timeMs = 0.0;
};

// One phrase's recordings, in time order, each handed to its note with the
// ones either side.
void giveToNotes (const std::vector<PlacedPhone>&, const std::vector<SungNote>&, std::vector<NotePhones>&);

// Every note's recordings, the notes in singing order.
std::vector<NotePhones> phonesFor (const std::vector<SungNote>&);

// How long a consonant takes ahead of the vowel after it, when there is room.
constexpr double consonantMs = 60.0;

} // namespace carve::voice::arpasing
