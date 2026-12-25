#pragma once

#include <cstddef>
#include <string>

// English lyrics, as both English singers read them: the UTAU singer on an
// ARPAsing bank (voice::arpasing) and the modelled singer (voice::vocal's
// parseEnglish). One reading, so a word the piano roll marks as sung is sung
// by either, and a word is shared out over the "+" notes after it the same
// way whichever of them sings it.
//
// The reading is carve-core's (carve-core/src/singing/english.rs), which says
// where the two singers differ; this is what the app itself needs of it.
namespace carve::voice::english
{

// The pronouncing dictionary: the CMU Pronouncing Dictionary as the web-voice
// prototype's tools/build-en-dict.mjs writes it ("word arpabet..." a line),
// compiled into the app as en-dict.txt. Kept by pointer, not copied, and
// indexed once, on first use; until it is handed one, words read as nothing
// (ARPAbet written out still reads). The first one handed in stays.
void setDictionary (const char* text, std::size_t size);
bool hasDictionary();

// A note's lyric that is not a word but what becomes of the one before it: "+"
// carries on its next syllable; "+~" or "+*" holds its vowel on instead.
bool isExtender (const std::string& lyric);

} // namespace carve::voice::english
