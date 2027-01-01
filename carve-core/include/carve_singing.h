// What Carve's singers share (carve-core/src/singing), for carve-daw's
// src/voice: how English lyrics are read, a UTAU voicebank and which of its
// recordings sing a note, the pitch it is sung at, and the note made of a
// recording. Implemented in src/ffi_singing.rs; keep the two in step. None of it is for the audio thread; any thread else, and
// several at once.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// UTF-8, by where it is and how long.
typedef struct CarveText
{
    const char* text;
    size_t len;
} CarveText;

// From here on a panic ends the process, as a crash would, rather than being
// caught and answered as for nothing: for the fuzzers, which would not see it.
void carve_abort_on_panic (void);

// The pronouncing dictionary ("word arpabet..." a line). Kept where it is, not
// copied: it must live as long as the process. The first one handed in stays.
void carve_english_set_dictionary (CarveText dictionary);
bool carve_english_has_dictionary (void);

// A lyric that carries on the word before it: "+", "+~" or "+*".
bool carve_english_is_extender (CarveText lyric);

//==============================================================================
// The pitch a UTAU singer sings a note at (singing/pitch.rs), as MIDI notes
// with a fraction; voice/SungPitch.h's Shape. NaN for what there is none of:
// the note before to glide from, the notes either side, and where the next
// one's line takes over.
typedef struct CarveSungShape
{
    double midi, from_midi;
    double glide_ms, vibrato, vibrato_hz, overshoot, scoop;
    double length_ms, before_midi, after_midi, handover_ms;
} CarveSungShape;

// How long before its start a note's line takes over from the one before.
double carve_sung_lead_ms (CarveSungShape shape);
// The line, `ms` from the note's start, with or without its vibrato.
double carve_sung_pitch_at (CarveSungShape shape, double ms, bool with_vibrato);
// The line pulled `snap` (0..100) of the way onto the nearest semitone.
double carve_sung_snapped (double midi, double snap);
double carve_sung_midi_for_hz (double hz);
// A step of a singer's dynamics (CC 11, 0..127) in dB from the velocities.
float carve_sung_dynamics_db (int step);

//==============================================================================
// A stretch of a voicebank's recording, taken apart with the WORLD vocoder to
// sing notes from (singing/utau.rs). NULL, with the reason in err, when it
// cannot be. Never changed once made, so notes can be sung from one at once.
typedef struct CarveRecording CarveRecording;

CarveRecording* carve_recording_new (const double* x, int num_samples, double sample_rate, char* err, size_t err_len);
void carve_recording_free (CarveRecording*);
size_t carve_recording_bytes (const CarveRecording*);    // the memory it takes
size_t carve_recording_frames (const CarveRecording*);

// The middle of a recording's voiced pitch [Hz]; 0 if none was found.
double carve_median_pitch (const double* x, int num_samples, double sample_rate);

// A note to sing: voice/VoiceSynth.h's NoteRender, from where it enters the
// recording. next_midi NaN: nothing to glide into. pitch_cents: drawn by hand,
// every 5 ms from the start of the output.
typedef struct CarveSungNote
{
    double stretch, consonant_ms, length_ms, preutter_ms, anchor_ms;
    double fade_in_ms, fade_out_ms, gain;
    CarveSungShape shape;
    double next_midi, next_start_ms, next_glide_ms;
    const float* pitch_cents;
    size_t pitch_count;
    double snap, gender, breath, brightness, modulation, normalize;
} CarveSungNote;

// How many samples a note is, at its recording's rate.
int carve_sung_note_samples (double length_ms, double sample_rate);
// The note into `out`, as much as there is room for. False, with the reason in
// err, when it cannot be.
bool carve_sing_note (const CarveRecording* recording, const CarveSungNote* note, float* out, int capacity,
                      char* err, size_t err_len);

//==============================================================================
// Kana and romaji (singing/kana.rs). Text is written with a 0 at its end, cut
// to fit.

// The vowel a lyric ends on: a, i, u, e, o, or n for ん. 0 for none.
char carve_kana_vowel_of (CarveText lyric);
// Hiragana for a lyric in romaji, at most three bytes a letter; empty when it
// is not romaji.
void carve_kana_from_romaji (CarveText romaji, char* out, size_t capacity);
// The names of a lyric's first consonant, likeliest first, a space between
// them: under 32 bytes.
void carve_kana_consonants_of (CarveText lyric, char* out, size_t capacity);
// "C4" is 60; -1 for no note of MIDI's.
int carve_midi_note_from_name (CarveText name);

//==============================================================================
// A UTAU voicebank (singing/voicebank.rs), from the text of its files. Never
// changed once made. Its entries go by number, from 0; -1 is none.
typedef struct CarveVoicebank CarveVoicebank;

// The singer's name in a character.txt, no longer than it; empty for none.
void carve_voicebank_name (CarveText character, char* out, size_t capacity);

// An oto.ini's text, and the folder it is in from the bank's own ("" or "."
// for that one).
typedef struct CarveOtoFile
{
    CarveText folder, text;
} CarveOtoFile;

CarveVoicebank* carve_voicebank_new (const CarveOtoFile* otos, int count, CarveText prefix_map, CarveText character_yaml);
void carve_voicebank_free (CarveVoicebank*);
int carve_voicebank_size (const CarveVoicebank*);
// 0 Japanese, a recording a lyric; 1 ARPAsing, 2 Korean, the steps between sounds.
int carve_voicebank_kind (const CarveVoicebank*);

// The voice colours to choose from (character.yaml's subbanks: whisper, power):
// how many, the bank's own voice among them and first; one's name, the bank's
// text; and one by its name, 0 for a name it does not have. A `color` below is
// one of these numbers, and a recording it lacks is sung in the bank's own.
int carve_voicebank_colors (const CarveVoicebank*);
CarveText carve_voicebank_color_name (const CarveVoicebank*, int i);
int carve_voicebank_color_named (const CarveVoicebank*, CarveText name);

// An entry's times in ms: voice/Voicebank.h's OtoEntry.
typedef struct CarveOto
{
    double offset_ms, consonant_ms, cutoff_ms, preutter_ms, overlap_ms;
} CarveOto;

// The oto.ini it is from, by its place in what the bank was made of, and the
// recording as a path from that file's folder. end_limit_ms: where in the file
// its sound has to stop if before its cutoff, 0 for nowhere. The text is the
// bank's.
typedef struct CarveOtoEntry
{
    CarveText alias;
    int oto;
    CarveText wav;
    CarveOto times;
    double end_limit_ms;
} CarveOtoEntry;

bool carve_voicebank_entry (const CarveVoicebank*, int i, CarveOtoEntry* out);

// An alias just as it is; and in a note's register first.
int carve_voicebank_find (const CarveVoicebank*, CarveText alias);
int carve_voicebank_lookup (const CarveVoicebank*, CarveText alias, int midi, int color);
// Which sings a lyric, after another (empty for none); which leads from its
// vowel into the next one's consonant; and which live notes are played from.
int carve_voicebank_resolve (const CarveVoicebank*, CarveText lyric, CarveText previous, int midi, int color);
int carve_voicebank_resolve_vc (const CarveVoicebank*, CarveText lyric, CarveText next, int midi, int color);
int carve_voicebank_preview (const CarveVoicebank*);

//==============================================================================
// Where recordings sit around a note (singing/layout.rs), in ms from its
// start: voice/UtauLayout.h's Timing, Part and NoteInput.
typedef struct CarveTiming
{
    int consonant, preutter_ms, overlap_ms;
} CarveTiming;

typedef struct CarvePart
{
    double stretch, asked_preutter_ms, anchor_ms, preutter_ms, overlap_ms, end_ms, fade_in_ms, fade_out_ms;
} CarvePart;

typedef struct CarveUtauNote
{
    CarveText lyric;
    int midi, color;
    double length_ms;
    CarveTiming timing;
    bool has_previous;
    CarveText previous_lyric;
    double previous_length_ms;
    bool has_next;
    CarveText next_lyric;
    int next_midi, next_color;
    double next_start_ms;
    CarveTiming next_timing;
} CarveUtauNote;

// The recordings that sing a note: how many, at most two -- its own, then a
// CVVC bank's into the next note's consonant. Room for two of each.
int carve_voicebank_lay_out (const CarveVoicebank*, const CarveUtauNote* note, int* entries, CarvePart* parts);

// English and Korean banks sing a phrase from recordings of the steps between
// sounds, placed over all of its notes (singing/arpasing.rs, korean.rs):
// voice/Arpasing.h's Phone and SungNote.
typedef struct CarvePhone
{
    CarveText previous, symbol, alias;
    double anchor_ms;
    bool holds;
} CarvePhone;

typedef struct CarvePhraseNote
{
    CarveText lyric;
    double start_ms, length_ms;
    bool follows_on;
    int midi, color;
} CarvePhraseNote;

// Every note's recordings, the notes in singing order. bank NULL: as any
// English one's.
typedef struct CarvePhones CarvePhones;
CarvePhones* carve_phones_new (const CarveVoicebank* bank, const CarvePhraseNote* notes, int count);
void carve_phones_free (CarvePhones*);
int carve_phones_count (const CarvePhones*, int note);
// Recording i of a note: -1 for the one before its first, and the count of
// them for the one after its last. False for none. The text is the phones'.
bool carve_phones_get (const CarvePhones*, int note, int i, CarvePhone* out);

// A note by its recordings, and the ones either side of them (NULL for none);
// next_*: of the note the one after is part of.
typedef struct CarvePhonesNote
{
    const CarvePhone* phones;
    int count;
    const CarvePhone* before;
    const CarvePhone* after;
    int midi, color;
    double length_ms;
    CarveTiming timing;
    int next_midi, next_color;
    CarveTiming next_timing;
} CarvePhonesNote;

// A recording as it is sung: its entry's number, and its times, the entry's
// but for one that holds a vowel on.
typedef struct CarveSungPart
{
    int entry;
    CarveOto times;
    CarvePart part;
} CarveSungPart;

// How many sing the note, at most note->count: room for that many.
int carve_voicebank_lay_out_phones (const CarveVoicebank*, const CarvePhonesNote* note, CarveSungPart* out);

// Whether an English bank, or this Korean one, has something to sing for a
// lyric.
bool carve_arpasing_sings (CarveText lyric);
bool carve_korean_sings (const CarveVoicebank*, CarveText lyric, int midi, int color);
// A note that holds the syllable before it on.
bool carve_korean_is_extender (CarveText lyric);
// The syllables a lyric spells, precomposed, at most three bytes for each of
// its own; empty when it is not Korean.
void carve_korean_hangul_of (CarveText lyric, char* out, size_t capacity);

// Where a placed recording's consonant, consonant_ms long in its entry, gives
// way to its vowel.
double carve_utau_consonant_end_ms (CarvePart part, double consonant_ms);

// One recording by itself, but for where it ends: its preutterance point at
// anchor_ms, previous_ms after the sound before it (NaN: there is none).
CarvePart carve_utau_place (CarveOto oto, CarveTiming timing, double anchor_ms, double previous_ms);

// Where in its file a recording's sound ends. end_limit_ms: where it has to
// stop whatever its cutoff, 0 for nowhere.
double carve_oto_end_ms (CarveOto oto, double end_limit_ms, double file_ms);

// What of its file it is sung from, for a preutterance and a consonant
// stretched as sung.
typedef struct CarveRegion
{
    double from_ms, to_ms, consonant_ms;
} CarveRegion;

CarveRegion carve_oto_region (CarveOto oto, double preutter_ms, double stretch, double end_limit_ms, double file_ms);

#ifdef __cplusplus
}
#endif
