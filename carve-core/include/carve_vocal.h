// The Modelled Voice's sound (carve-core/src/instruments/vocal_model), for
// carve-daw's VocalModelKernel: the app plans what is sung into events
// (src/voice/VocalScore.h) and hands them over; the voice and its room are
// rendered here. Implemented in src/ffi_vocal.rs; keep the two in step.
//
// carve_vocal_schedule, carve_vocal_render and the getters are for the audio
// thread: they neither allocate nor free.
#pragma once

#include <stdbool.h>
#include <stdint.h>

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

// The live keys' planning (carve-core/src/instruments/vocal_model/score.rs,
// VocalScore.cpp's planNote, planRelease, leadTime and pressureFor), for
// tests/VocalPlannerTests.cpp to hold against the app's own, which plans a
// pattern's notes. Plain functions of their arguments: no allocation.

// One mora of a lyric, as carve-daw's voice::vocal::Mora (VocalScore.h)
// lays it out: sixteen bytes, the bools 0 or 1.
typedef struct CarveMora
{
    uint8_t c, pal, v, en, n_pre, n_coda;
    uint8_t pre[3];
    uint8_t coda[4];
    uint8_t v2, stress, cont;
} CarveMora;

// VocalScore.h's Expression, SungNote and PlanState, the same layouts.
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

// planNote into `out` (room for 128, VocalScore.h's EventList::capacity):
// how many it wrote. `prev` and `next` may be NULL.
int carve_vocal_plan_note (const CarveVocalSungNote* note, const CarveVocalSungNote* prev, const CarveVocalSungNote* next,
                           CarveVocalPlanState* state, double center, CarveVocalEvent* out);
// planRelease into `out` (room for 128): `narrow` -1 for the short form
// (narrow from the last vowel, not quick), else 0 or 1 with `quick`.
int carve_vocal_plan_release (double te, double dur, double gap_after, CarveVocalPlanState* state, int narrow, int quick,
                              CarveVocalEvent* out);
double carve_vocal_lead_time (const CarveMora* mora);
double carve_vocal_pressure_for (int midi, uint8_t vowel, double center, double dyn);

#ifdef __cplusplus
}
#endif
