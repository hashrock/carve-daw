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

// The delay the effect adds, in samples, after carve_fx_prepare.
double carve_fx_latency (const CarveFx*);

// What the effect publishes for its editor after a block (the C++ kernel's
// Shared meters): copies at most `capacity` values into `out`, returns how
// many it has. Audio thread, after carve_fx_process.
size_t carve_fx_meters (const CarveFx*, float* out, size_t capacity);
// The song's tempo where the next block starts, before carve_fx_process, for
// a kernel whose PluginInfo has readsTempo. Audio thread; allocates nothing.
void carve_fx_set_tempo (CarveFx*, double bpm);

// ys[i] for xs[i] from one of the type's editor graphs ("response": Hz in,
// dB out). False for a type or graph there is none of.
bool carve_fx_graph (const char* type_name, const char* graph,
                     const float* params, size_t num_params, double sample_rate,
                     const float* xs, float* ys, size_t count);

#ifdef __cplusplus
}
#endif
