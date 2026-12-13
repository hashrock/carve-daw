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

#ifdef __cplusplus
}
#endif
