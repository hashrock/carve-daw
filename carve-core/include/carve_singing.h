// What Carve's singers share (carve-core/src/singing), for carve-daw's
// src/voice: how English lyrics are read. Implemented in src/ffi_singing.rs;
// keep the two in step. None of it is for the audio thread.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// UTF-8, by where it is and how long.
typedef struct CarveText
{
    const char* text;
    size_t len;
} CarveText;

// The pronouncing dictionary ("word arpabet..." a line). Kept where it is, not
// copied: it must live as long as the process. The first one handed in stays.
void carve_english_set_dictionary (CarveText dictionary);
bool carve_english_has_dictionary (void);

bool carve_english_is_vowel (CarveText symbol);
bool carve_english_is_symbol (CarveText symbol);
bool carve_english_is_extender (CarveText lyric);

// One ARPAbet sound: its name, 0 at the end; its stress, -1 where none was
// written; and whether a word starts on it.
typedef struct CarveSymbol
{
    char name[6];
    int8_t stress;
    bool starts_word;
} CarveSymbol;

// The sounds a lyric sings, as many as `out` has room for: how many there are.
int carve_english_pronounce (CarveText lyric, CarveSymbol* out, int capacity);

// What a note takes of the word it is part of (voice/EnglishLyric.h's Share).
typedef struct CarveLyricShare
{
    bool sung, holds, ends_word;
    uint32_t word, first, count;
} CarveLyricShare;

// `count` notes' lyrics and how many syllables each has; `out` has room for as
// many shares.
void carve_english_share_out (const CarveText* lyrics, const uint32_t* syllables, int count, CarveLyricShare* out);

#ifdef __cplusplus
}
#endif
