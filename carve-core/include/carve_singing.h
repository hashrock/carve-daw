// What Carve's singers share (carve-core/src/singing), for carve-daw's
// src/voice: how English lyrics are read, the pitch a UTAU singer sings, and
// the note it makes of a recording. Implemented in src/ffi_singing.rs; keep
// the two in step. None of it is for the audio thread; any thread else, and
// several at once.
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

#ifdef __cplusplus
}
#endif
