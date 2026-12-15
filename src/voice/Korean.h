#pragma once

#include <vector>

#include <juce_core/juce_core.h>

#include "Arpasing.h"
#include "Voicebank.h"

// Korean for a UTAU singer with a CVVC voicebank: lyrics in Hangul, a
// syllable a note, sung from recordings named in romanised jamo -- "ga" for
// the start of a syllable, "a g" for the way out of its vowel into the next
// one's consonant, "a N" for its batchim (final consonant), "N g" from that
// into the next consonant, "a R" into silence.
//
// What is written is not what is sung: the consonants where two syllables
// meet change each other (the standard pronunciation's rules), so the notes
// of a phrase are read together. The choice of recordings follows OpenUtau's
// Korean CVVC phonemizer (MIT; RYUUSEI & EX3).
namespace carve::voice::korean
{

// A syllable as its three jamo, each by its place in Unicode's order: onset
// 0-18 (11 is the silent one), vowel 0-20, coda 0-27 (0 is none).
struct Syllable
{
    int onset = 11, vowel = 0, coda = 0;

    bool operator== (const Syllable&) const = default;
};

// The syllables a lyric spells: Hangul, whether precomposed or in the
// conjoining jamo macOS hands over, or one syllable romanised as the banks
// name it ("gang"). Empty for anything else.
std::vector<Syllable> syllablesOf (const juce::String& lyric);

// Hangul back from syllables, precomposed.
juce::String toHangul (const std::vector<Syllable>&);

// The syllables of a phrase as they are said, each coda and the onset after
// it changed by one another, the last coda by the silence after it:
// 같이 -> 가치, 국물 -> 궁물, 좋다 -> 조타. What is left of the codas is
// one of the seven that are said.
std::vector<Syllable> pronounce (std::vector<Syllable>);

// A note that holds the syllable before it on: "-", "+", "~" or a long mark.
bool isExtender (const juce::String& lyric);

// Whether the bank has something to sing for a lyric: Hangul it has the
// start of, an extender, or an alias as typed ("br", "a g").
bool sings (const Voicebank&, const juce::String& lyric, int midiNote);

// Every note's recordings, the notes in singing order, as
// arpasing::phonesFor gives an English bank's.
std::vector<arpasing::NotePhones> phonesFor (const Voicebank&, const std::vector<arpasing::SungNote>&);

} // namespace carve::voice::korean
