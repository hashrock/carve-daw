// The Modelled Voice (carve-core/src/instruments/vocal_model), for carve-daw:
// a part's notes planned ahead (src/voice/VocalScore.cpp calls it; the kernel
// plays them), and, for the app's tests, the voice and its room on their own.
// Implemented in src/ffi_vocal.rs; keep the two in step.
//
// carve_vocal_schedule, carve_vocal_render and the getters are for the audio
// thread: they neither allocate nor free.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "carve_singing.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveVocal CarveVocal;

// VocalModel.h's Options, field for field (vowel_nasal: a i u e o).
typedef struct CarveVocalOptions
{
    double tract_length, fold, breath, vibrato, vibrato_rate, drift, volume, brightness;
    double throat, nasal, press, clarity, body, ring, air, register_mix, twang, resonance;
    double pharynx, jitter, shimmer;
    double vowel_nasal[5];
    int32_t seed;
    int32_t vowel_preset;
} CarveVocalOptions;

// VocalModel.h's Event, the same layout (the app passes its own as they are):
// kind 0 ramp, 1 vowel, 2 close, 3 open.
typedef struct CarveVocalEvent
{
    double t;
    uint8_t kind;
    uint8_t target;
    double value;
    double duration;
} CarveVocalEvent;

// Null options: the defaults. Not on the audio thread (nor is free).
CarveVocal* carve_vocal_new (double sample_rate, const CarveVocalOptions* options);
void carve_vocal_free (CarveVocal*);

// key: VocalModel.h's Synth::Key.
void carve_vocal_set_option (CarveVocal*, int key, double value);
void carve_vocal_set_vowel_preset (CarveVocal*, int index);

// Events at their times plus offset, on the voice's clock (carve_vocal_time).
void carve_vocal_schedule (CarveVocal*, const CarveVocalEvent* events, int count, double offset);
void carve_vocal_clear (CarveVocal*);
void carve_vocal_silence (CarveVocal*);

// Overwrites num_samples samples of left and right (right null for one
// channel), the room's wet share added.
void carve_vocal_render (CarveVocal*, float* left, float* right, int num_samples, float wet);

double carve_vocal_time (const CarveVocal*);
double carve_vocal_center (const CarveVocal*);
bool carve_vocal_is_voiced (const CarveVocal*);
double carve_vocal_measured_hz (const CarveVocal*);

// One note's planning (score.rs), as the live keys are planned, for the app's
// tests. Plain functions of their arguments: no allocation.

// One mora of a lyric, as carve-daw's voice::vocal::Mora (VocalScore.h)
// lays it out: sixteen bytes, the bools 0 or 1.
typedef struct CarveMora
{
    uint8_t c, pal, v, en, n_pre, n_coda;
    uint8_t pre[3];
    uint8_t coda[4];
    uint8_t v2, stress, cont;
} CarveMora;

// score.rs's Expression, SungNote and PlanState, the same layouts.
typedef struct CarveVocalExpression
{
    double scoop, accent;
    uint8_t end;
    double end_depth, vib, g, bounce, over;
} CarveVocalExpression;

typedef struct CarveVocalSungNote
{
    double t, dur;
    int32_t midi;
    CarveMora mora;
    double dyn;
    uint8_t open;
    double speed;
    uint8_t has_expression;
    CarveVocalExpression x;
} CarveVocalSungNote;

typedef struct CarveVocalPlanState
{
    int32_t vowel, nasal;
    uint8_t abd_open;
    int8_t hold[4];
} CarveVocalPlanState;

// One note's moves into `out` (room for 128, score.rs's EventList::CAPACITY):
// how many it wrote. `prev` and `next` may be NULL.
int carve_vocal_plan_note (const CarveVocalSungNote* note, const CarveVocalSungNote* prev, const CarveVocalSungNote* next,
                           CarveVocalPlanState* state, double center, CarveVocalEvent* out);
// The end of a phrase into `out` (room for 128): `narrow` -1 for the short form
// (narrow from the last vowel, not quick), else 0 or 1 with `quick`.
int carve_vocal_plan_release (double te, double dur, double gap_after, CarveVocalPlanState* state, int narrow, int quick,
                              CarveVocalEvent* out);
double carve_vocal_pressure_for (int midi, uint8_t vowel, double center, double dyn);

// The moras a lyric is sung as (lyric.rs), as many as `out` has room for: how
// many there are.
int carve_vocal_read_lyric (CarveText lyric, bool english, CarveMora* out, int capacity);

// A whole part planned ahead (part.rs): its notes in singing order. An empty
// lyric sings あ (or aa); one that reads as nothing is silent. Not on the
// audio thread.
typedef struct CarveVocalPartNote
{
    double start, length;   // seconds
    int32_t midi, velocity; // velocity 100: as planned
    CarveText lyric;
} CarveVocalPartNote;

// VocalScore.h's PhoneSpan, the same layout: kind 0 consonant, 1 vowel, 2 held.
typedef struct CarveVocalSound
{
    uint8_t kind, c, v, v2;
    double start, end;
} CarveVocalSound;

// A point of a pitch drawn by hand: seconds on the part's clock, and how far
// from the pitch the part is sung at by itself.
typedef struct CarveVocalBend
{
    double t, semitones;
} CarveVocalBend;

typedef struct CarveVocalPart CarveVocalPart;

// `center` is carve_vocal_center's, `strength` the expression's (0: as
// written), `speed` CarveVocalSungNote's for every note; `describe` for the
// sounds too; `drawn` the pitch drawn over it, in time order, straight between
// the points (none: 0). NULL, and why in `err`, if it could not be planned.
CarveVocalPart* carve_vocal_plan_part (const CarveVocalPartNote* notes, int count, double center, double strength,
                                       double speed, bool english, bool describe,
                                       const CarveVocalBend* drawn, int drawn_count, char* err, size_t err_len);
// A note's events at absolute times on the part's clock, or its sounds: how
// many, `out` set to the first. They last until the part is freed.
int carve_vocal_part_events (const CarveVocalPart*, int note, const CarveVocalEvent** out);
int carve_vocal_part_sounds (const CarveVocalPart*, int note, const CarveVocalSound** out);
// The pitch the part is sung at by itself at `t` [s], a MIDI note with a
// fraction, the vibrato left out; NaN when it sings nothing.
double carve_vocal_part_pitch_at (const CarveVocalPart*, double t);
void carve_vocal_part_free (CarveVocalPart*);

// What a sound is, to show ("sh", "ow"): `out` needs 8 bytes.
void carve_vocal_phone_name (const CarveVocalSound* sound, bool english, char* out, size_t out_len);

#ifdef __cplusplus
}
#endif
