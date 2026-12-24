// The WORLD vocoder (carve-core/src/world.rs, on world-rs), for the UTAU
// singer's note synthesis (src/voice/VoiceSynth.cpp). Implemented in
// src/ffi_world.rs; keep the two in step.
//
// Not for the audio thread: everything here allocates. Any thread else, and
// several at once.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveWorldAnalysis CarveWorldAnalysis;

// The range a recording's pitch is looked for in, and how far apart the
// frames are.
typedef struct CarveWorldReading
{
    double f0_floor, f0_ceil, frame_period_ms;
} CarveWorldReading;

// The rows of an analysis, valid until it is freed: fft_size / 2 + 1 bins to
// a frame, frame by frame; f0 is 0 where the recording is unvoiced. Read with
// pitch_only, there is the f0 alone and fft_size is 0.
typedef struct CarveWorldFrames
{
    int num_frames;
    int fft_size;
    const double* f0;
    const float* spectrum;
    const float* aperiodicity;
} CarveWorldFrames;

// Null, with the reason in err, when the recording cannot be read.
CarveWorldAnalysis* carve_world_analyse (const double* x, int num_samples, double sample_rate,
                                         CarveWorldReading reading, bool pitch_only, char* err, int err_len);
CarveWorldFrames carve_world_frames (const CarveWorldAnalysis*);
void carve_world_free (CarveWorldAnalysis*);

// num_samples samples into out, from num_frames frames laid out as above but
// in doubles. False, with the reason in err and out untouched, when it cannot.
bool carve_world_synthesise (const double* f0, const double* spectrum, const double* aperiodicity,
                             int num_frames, int fft_size, double frame_period_ms, double sample_rate,
                             double* out, int num_samples, char* err, int err_len);

#ifdef __cplusplus
}
#endif
