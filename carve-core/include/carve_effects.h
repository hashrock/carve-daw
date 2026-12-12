// carve-core's ported effects (src/effects/), for a host that keeps its own
// plugin shell and parameters (carve-daw's kernels::RustPort). Implemented in
// src/ffi_effects.rs; keep the two in step.
//
// An effect is made by its PLUGIN type name ("carveFilter") and fed one float
// per parameter, in the order of the C++ kernel's parameter table, each
// block. carve_fx_process is the only call for the audio thread: it neither
// allocates nor frees. carve_fx_graph allocates nothing and may be called
// from any thread.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveFx CarveFx;

// Null for a type that is not ported.
CarveFx* carve_fx_new (const char* type_name);
void carve_fx_free (CarveFx*);
void carve_fx_prepare (CarveFx*, double sample_rate, int max_block);
void carve_fx_process (CarveFx*, const float* params, size_t num_params,
                       float* const* channels, int num_channels, int num_samples);

// A block with what the host knows besides audio and parameters, for the
// ports that use it (carve_fx_process is this with all of it empty):
// every channel the host has (the ones after the audio pair are its own,
// such as a sidechain), the transport, values it hands over (inputs), values
// the effect reports back (outputs, meters), and timed events (the Ducker's
// kick notes, as pairs of a time in seconds and the seconds a beat lasts).
// What a type's inputs, outputs and events are is its port's (src/effects).
typedef struct CarveFxBlock
{
    const float* params;
    size_t num_params;
    float* const* channels;
    int num_channels;
    int num_samples;
    bool playing;
    double time;
    double bpm;
    const float* inputs;
    size_t num_inputs;
    float* outputs;
    size_t num_outputs;
    const double* events;
    size_t num_events;   // doubles, not pairs
} CarveFxBlock;

void carve_fx_process_block (CarveFx*, const CarveFxBlock*);

// The delay the effect adds, in samples, after carve_fx_prepare.
double carve_fx_latency (const CarveFx*);

// ys[i] for xs[i] from one of the type's editor graphs ("response": Hz in,
// dB out). False for a type or graph there is none of.
bool carve_fx_graph (const char* type_name, const char* graph,
                     const float* params, size_t num_params, double sample_rate,
                     const float* xs, float* ys, size_t count);

#ifdef __cplusplus
}
#endif
