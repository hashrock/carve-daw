// carve-core's Wavetable synth on its own, for a host with its own sequencer
// and parameters (carve-daw's WavetablePlugin). Implemented in
// src/ffi_wavetable.rs; keep the two in step.
//
// Threading: an engine is driven by one thread at a time. The functions
// marked "audio thread" neither allocate nor free; the rest may.
//
// Tables are reference counted. Each carve_wt_table_* call that returns one
// gives the caller a reference, given back with carve_wt_table_release (which
// frees on the last one, so not on the audio thread). An engine only borrows
// the tables passed to carve_wt_engine_set_tables: keep them alive until the
// next set_tables call, or until the engine is freed.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveWtTable CarveWtTable;
typedef struct CarveWtEngine CarveWtEngine;

#define CARVE_WT_NUM_MOD_SLOTS 8

typedef struct CarveWtOsc
{
    bool on;
    float position, semitones, cents, level, pan;
    int32_t voices;
    float detune, blend, width, phase, random_phase;
    int32_t warp;          // off, sync, bend, pwm, mirror, fm, feedback, fold
    float warp_amount;
} CarveWtOsc;

typedef struct CarveWtEnv
{
    float attack, decay, sustain, release;
} CarveWtEnv;

typedef struct CarveWtLfo
{
    int32_t shape;         // sine, triangle, sawUp, sawDown, square, sampleHold, smoothRandom
    float rate_hz;
    bool retrigger;
} CarveWtLfo;

typedef struct CarveWtModSlot
{
    int32_t source, dest;
    float amount;
} CarveWtModSlot;

// wt::Settings, field for field.
typedef struct CarveWtSettings
{
    CarveWtOsc osc[2];
    bool sub_on;
    int32_t sub_shape, sub_octave;
    float sub_level;
    bool noise_on;
    float noise_level, noise_colour;
    int32_t filter;        // off, lp12, lp24, hp12, hp24, bp12, notch
    float cutoff, resonance, drive, key_track, env_amount;
    CarveWtEnv amp, env2, env3;
    CarveWtLfo lfo[2];
    CarveWtModSlot mod_slots[CARVE_WT_NUM_MOD_SLOTS];
    int32_t polyphony;
    bool legato;
    float glide, bend_range, velocity, volume;
} CarveWtSettings;

// sizeof (CarveWtSettings) as the library sees it: check it matches.
size_t carve_wt_settings_size (void);

// Tables. Not on the audio thread.
int carve_wt_num_factory_tables (void);
// UTF-8, never freed; empty if out of range.
const char* carve_wt_factory_table_name (int index);
const char* carve_wt_factory_table_category (int index);
const CarveWtTable* carve_wt_table_factory (int index);   // null if out of range
// num_samples of 2048-sample single-cycle frames; DC removed and normalised. Null with fewer than 2048.
const CarveWtTable* carve_wt_table_from_frames (const float* frames, size_t num_samples);
void carve_wt_table_release (const CarveWtTable*);

// The table's frames as given, normalised (num_frames * 2048 floats): what an
// editor draws. Points into the table, valid while the caller holds it.
const float* carve_wt_table_raw (const CarveWtTable*, size_t* num_frames);

// Engines. new / free / prepare: not on the audio thread.
CarveWtEngine* carve_wt_engine_new (void);
void carve_wt_engine_free (CarveWtEngine*);
void carve_wt_engine_prepare (CarveWtEngine*, double sample_rate);

// Audio thread.
void carve_wt_engine_set_tables (CarveWtEngine*, const CarveWtTable* a, const CarveWtTable* b);
void carve_wt_engine_set_settings (CarveWtEngine*, const CarveWtSettings*);
void carve_wt_engine_handle_midi (CarveWtEngine*, const uint8_t* data, size_t size);
void carve_wt_engine_all_notes_off (CarveWtEngine*);
// Writes num_samples to each; with right null, the mix of both into left.
void carve_wt_engine_render (CarveWtEngine*, float* left, float* right, int num_samples);
int carve_wt_engine_voice_count (CarveWtEngine*);
float carve_wt_engine_live_position (CarveWtEngine*, int osc);

#ifdef __cplusplus
}
#endif
