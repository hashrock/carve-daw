#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// English lyrics, as both English singers read them: the UTAU singer on an
// ARPAsing bank (voice::arpasing) and the modelled singer (voice::vocal's
// parseEnglish). One reading, so a word the piano roll marks as sung is sung
// by either, and a word is shared out over the "+" notes after it the same
// way whichever of them sings it.
//
// What each does with the sounds differs, and stays theirs: the UTAU singer
// looks up a recording for each step from one sound into the next, the
// modelled one moves its tongue and lips (VocalScore's consonants and vowel
// shapes).
//
// So, deliberately, does which syllable a consonant between two vowels joins.
// ARPAsing puts them all at the head of the next syllable, because its
// recordings join one sound to the next; the modelled singer does that for
// one, but of two or more it ends the syllable before with the first (so
// twinkle's ng sounds on the first note). Both are ways to sing it; sharing
// one rule would lose either.
//
// No JUCE: the modelled singer's planning is plain C++.
namespace carve::voice::english
{

// The pronouncing dictionary: the CMU Pronouncing Dictionary as the web-voice
// prototype's tools/build-en-dict.mjs writes it ("word arpabet..." a line),
// compiled into the app as en-dict.txt. Kept by pointer, not copied, and
// indexed once, on first use; until it is handed one, words read as nothing
// (ARPAbet written out still reads). The first one handed in stays.
void setDictionary (const char* text, std::size_t size);
bool hasDictionary();

// A word's line in that dictionary, as it has it ("hh ah0 l ow1" for
// "hello"): lower case, punctuation-free words only.
std::optional<std::string> lookUp (const std::string& word);

// One ARPAbet sound: its symbol in lower case without the stress digit, and
// the stress (0 weak, 1 primary, 2 secondary; -1 where none was written --
// a consonant, or a vowel typed without one).
struct Symbol
{
    std::string name;
    int stress = -1;

    bool operator== (const Symbol&) const = default;
};

using Word = std::vector<Symbol>;

// The sounds a lyric sings, a word at a time:
//
//   words      looked up in the dictionary ("Hello," is hello), any number,
//              split by spaces; [hello] in brackets is a word too
//   symbols    ARPAbet written out, with a dot or a stress digit
//              ("hh.ah0.l.ow1"), or in brackets ("[r iy d]"), as one word;
//              or, failing the dictionary, a lyric that is nothing but symbols
//
// Empty for a lyric that reads as neither -- a word the dictionary does not
// have -- and for an empty lyric or an extender, which callers give their
// own meaning to.
std::vector<Word> pronounce (const std::string& lyric);

// The ARPAbet symbols, including those the CMU dictionary does not use but a
// singer may type (axr ix ux, the syllabic el em en, the flap dx, the glottal
// stop q). isSymbol takes a symbol without its stress digit.
bool isVowel (const std::string& symbol);
bool isSymbol (const std::string& symbol);

// What a note's lyric is to the word before it: "+" carries on its next
// syllable; "+~" or "+*" holds its vowel on instead.
bool isExtender (const std::string& lyric);
bool holdsVowel (const std::string& lyric);

// A word shared out over its notes: the note that starts it and the
// extenders straight after it. Each note that takes syllables -- the first,
// and every "+" -- takes one, the last of them whatever is left; "+~" notes,
// and "+" notes past the word's syllables, hold the vowel before them.
struct Share
{
    bool sung = false;        // a note of a word (false: a word nothing reads, or an extender with no word before it)
    bool holds = false;       // holds the vowel before it, taking no syllable
    bool endsWord = false;    // the word's last note: it takes the word's final consonants
    std::size_t word = 0;     // the index of the note that starts its word
    std::size_t first = 0, count = 0;   // the syllables it takes, by index into its word's
};

// `syllablesIn (i)` is how many syllables note i's lyric has (0 for one that
// reads as nothing); it is asked only of notes that are not extenders.
std::vector<Share> shareOut (const std::vector<std::string>& lyrics,
                             const std::function<std::size_t (std::size_t)>& syllablesIn);

} // namespace carve::voice::english
