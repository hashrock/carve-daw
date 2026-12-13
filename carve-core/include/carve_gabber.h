// The Kick Designer's offline render (carve-core/src/instruments/gabber_kick/
// dsp.rs), for carve-daw's GabberKickPlugin::renderKick: the app keeps the
// patch, its editor and the stages' JSON in the plugin's tree, and the kick
// a note plays is rendered here, off the audio thread, then handed to the
// ported kernel (carve_fx_set_kick). Implemented in src/ffi_gabber.rs; keep
// the two in step.
//
// None of these are for the audio thread: they allocate.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// GabberKickDsp.h's Point, Stage and Patch, field for field. A stage's shape
// is gabber::Shape's number (linear, soft clip, hard clip, asymmetric,
// wavefold, rectifier); its points are the curve as stored.
typedef struct CarveGabberPoint
{
    double x, y;
} CarveGabberPoint;

typedef struct CarveGabberStage
{
    bool enabled;
    double start_freq, end_freq, start_gain, end_gain, q, drive, mix, output;
    int shape;
    const CarveGabberPoint* points;
    size_t num_points;
} CarveGabberStage;

typedef struct CarveGabberPatch
{
    double base, sweep, pitch_decay, attack, duration, click, noise;
    const CarveGabberStage* stages;
    size_t num_stages;
    double gain;
    bool normalize;
} CarveGabberPatch;

// How many samples the kick of `patch` at `rate` has, without rendering it.
size_t carve_gabber_kick_frames (const CarveGabberPatch* patch, double rate);

// Renders the kick of `patch` at `rate` into `out`, which has room for
// `capacity` samples; returns how many it has (nothing is written when that
// is more than `capacity`). `peak` gets its peak after the gain and before
// the ceiling's protection, `limited` whether that protection turned it
// down (either may be null).
size_t carve_gabber_render (const CarveGabberPatch* patch, double rate, float* out, size_t capacity,
                            double* peak, bool* limited);

// For --check-rust-ports: the kick of a patch given as carve-core's JSON
// spec (instruments::gabber_kick::patch_from_json: the patch's fields, the
// stages as an array, their numbers rounded as the plugin tree's JSON
// rounds them), as carve_gabber_render renders it. The text's numbers are
// read as juce::JSON reads them (gabber_kick::dsp::juce_json_parse), as the
// web playground reads the stages' text. 0 for a spec it cannot read.
size_t carve_gabber_render_spec (const char* spec_json, double rate, float* out, size_t capacity);

// For --check-rust-ports: what a number becomes through the plugin tree's
// JSON (juce::JSON writes it with 15 decimals and reads it keeping 18
// digits), as carve-core works it out (gabber_kick::dsp::
// juce_json_round_trip).
double carve_gabber_json_round_trip (double value);

#ifdef __cplusplus
}
#endif
