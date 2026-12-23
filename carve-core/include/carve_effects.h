// carve-core's ported effects (src/effects/), for a host that keeps its own
// plugin shell and parameters (carve-daw's kernels::RustPort). Implemented in
// src/ffi_effects.rs; keep the two in step.
//
// An effect is made by its PLUGIN type name ("carveFilter") and fed one float
// per parameter, in the order of the C++ kernel's parameter table, each
// block. carve_fx_process_block and carve_fx_meters are the calls for the
// audio thread: they neither allocate nor free. carve_fx_graph allocates nothing and may be called
// from any thread.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveFx CarveFx;

// Null for a type that is not ported.
CarveFx* carve_fx_new (const char* type_name);
void carve_fx_free (CarveFx*);
void carve_fx_prepare (CarveFx*, double sample_rate, int max_block);
// carve_fx_prepare with the parameters' values as they are when it is
// prepared (`count` of them): a type whose state is made from them (the
// Modelled Voice's voice) makes it from these; the rest ignore them.
void carve_fx_prepare_with (CarveFx*, double sample_rate, int max_block, const float* params, size_t count);

// The Modelled Voice played as carve-core plays it natively: where its plans
// and live lyric are (carve_engine.h's CarvePlanTable, live until it is
// bound to another or NULL). Not on the audio thread. Other types ignore it.
struct CarvePlanTable;
void carve_fx_bind_plans (CarveFx*, const struct CarvePlanTable* table);
// One block, in place, with what the host knows besides audio and
// parameters: every channel it has (the ones after the audio pair are its
// own, such as a sidechain), the transport and the tempo (a kernel whose
// PluginInfo has readsTempo follows `bpm`), values it hands over (inputs),
// and timed events (the Ducker's kick notes, as pairs of a time in seconds
// and the seconds a beat lasts). What a type's inputs and events are is its
// port's (src/effects); a type with none of them ignores them.
// One MIDI message, for a ported instrument (Slate, the Electric Bass): its
// time in seconds from the block's first sample, as juce::MidiMessage's
// timestamp, its first bytes (the rest zero) and how many it has. A SysEx
// longer than `data` keeps its true size, which says its bytes are not all
// here.
typedef struct CarveFxMidi
{
    double time;
    unsigned char data[16];
    unsigned int size;
} CarveFxMidi;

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
    const double* events;
    size_t num_events;   // doubles, not pairs
    // An instrument's notes, in the host's order, and whether every sounding
    // note stops before them (the transport stopped or jumped). An effect
    // gets none.
    const CarveFxMidi* midi;
    size_t num_midi;
    bool all_notes_off;
    // A render (an export or a bounce) rather than live playback: an
    // instrument with a cheaper real-time quality plays its best.
    bool rendering;
} CarveFxBlock;

void carve_fx_process_block (CarveFx*, const CarveFxBlock*);

// One of a sampler's sounds (kernels::sampler::SoundView): an excerpt of a
// file's audio, the keys it answers and how it sits in the mix. `left` and
// `right` (the same for a mono file) hold `frames` samples at `sample_rate`;
// `audio` is the file's identity, shared by every sound cut from it.
typedef struct CarveFxSound
{
    const float* left;
    const float* right;
    const void* audio;
    double sample_rate;
    int frames;
    int start, length;
    int root_note, min_note, max_note;
    float gain_db, pan;
} CarveFxSound;

// A sampler's new set of sounds, before the block that plays it: the port
// keeps the pointers, which must stay valid until a later call hands a set
// without that `audio` (it stops what plays of audio the new set lacks
// there). Room for 1024 sounds; past that the rest are dropped. Audio
// thread: no allocation. A type without sounds ignores it.
void carve_fx_set_sounds (CarveFx*, const CarveFxSound* sounds, size_t count);

// An SF2 font as the SF2 player plays it: TinySoundFont's tsf_preset array
// (each with its tsf_region array, the layout carve-core's
// instruments/soundfont/font.rs mirrors) and its samples as floats.
typedef struct CarveFxFont {
    const void* presets;
    int preset_count;
    const float* samples;
    size_t sample_count;
} CarveFxFont;

// An SF2 player's font and preset, before the block that plays them: null is
// none (silence). The same font as the last only changes the preset; another
// starts fresh voices. The port keeps the pointers, which must stay valid
// until a later call hands another font. Audio thread: no allocation. A type
// without a font ignores it.
void carve_fx_set_font (CarveFx*, const CarveFxFont* font, int bank, int preset);

// The SFZ Player's instrument (kernels::sfz::SourceView): its regions in the
// file's order, each with its sample's audio (left null: a sample that could
// not be read) and its controller conditions as a range of `controllers`;
// each controller's value before the song moves it; which keys switch
// articulation rather than play, and which a release trigger answers; and
// the switch in force before one is pressed. Enums as kernels::sfz's.
typedef struct CarveFxSfzRegion {
    const float* left;
    const float* right;
    int64_t frames;
    double sample_rate;
    int channels;
    int lo_key, hi_key, lo_vel, hi_vel;
    int key_center;
    float key_track;
    int transpose;
    float tune, bend_up, bend_down;
    float volume, amplitude, pan, amp_vel_track;
    int64_t offset, end, loop_start, loop_end;
    int loop_mode, trigger;
    float amp_delay, amp_attack, amp_hold, amp_decay, amp_sustain, amp_release;
    int seq_length, seq_position;
    float lo_rand, hi_rand;
    int sw_last, sw_down, sw_up, sw_previous;
    int group, off_by, off_mode;
    unsigned int first_controller, num_controllers;
    float width;
    int velocity_curve;
    unsigned int first_modulation, num_modulations;
} CarveFxSfzRegion;

typedef struct CarveFxSfzController {
    int cc, lo, hi;
} CarveFxSfzController;

typedef struct CarveFxSfzModulation {
    int target, cc;
    float depth;
    int curve;
} CarveFxSfzModulation;

typedef struct CarveFxSfz {
    const CarveFxSfzRegion* regions;
    size_t num_regions;
    const CarveFxSfzController* controllers;
    size_t num_controllers;
    float initial_controllers[128];
    unsigned char switch_keys[128];
    unsigned char release_keys[128];
    int initial_switch;
    const CarveFxSfzModulation* modulations;
    size_t num_modulations;
    const float (*curves)[128];
    size_t num_curves;
} CarveFxSfz;

// The SFZ Player's instrument, before the block that plays it: null is none
// (silence). Every voice of the last one stops. The port keeps the pointers,
// which must stay valid until a later call hands another. Audio thread: no
// allocation. A type without one ignores it.
void carve_fx_set_sfz (CarveFx*, const CarveFxSfz* sfz);

// An SF2 file read by carve-core's own reader (the web page has no
// TinySoundFont), for --check-rust-ports to hold against TinySoundFont's:
// null if it is not one. carve_sf2_view's pointers live as long as the font.
typedef struct CarveSf2 CarveSf2;
CarveSf2* carve_sf2_parse (const unsigned char* bytes, size_t length);
CarveFxFont carve_sf2_view (const CarveSf2*);
void carve_sf2_free (CarveSf2*);

// The break slicer's loop (kernels::breakslicer::LoopView): its audio as
// two channels of `frames` samples at `sample_rate` (the left again for a
// mono file), the cuts in the file's own frames, in order, and how fast it
// plays (1 as recorded). `audio` is the file's identity, null when it did
// not load.
typedef struct CarveFxLoop {
    const float* left;
    const float* right;
    const void* audio;
    double sample_rate;
    int frames;
    int num_slices;
    const double* slices;
    double rate;
} CarveFxLoop;

// A break slicer's loop, before the block that plays it: null is none
// (silence). Another loop's audio stops what was sounding. The port keeps the
// pointers, which must stay valid until a later call hands another loop.
// Audio thread: no allocation. A type without a loop ignores it.
void carve_fx_set_loop (CarveFx*, const CarveFxLoop* source);

// One of the UTAU singer's snippets -- a note, synthesised -- or its
// live-note recording (UtauKernel::SnippetView): `frames` mono samples at
// `sample_rate`, the id its trigger names (-1 for the recording) and the
// recording's pitch `hz` (0 if none was found). `handle` is the host's
// identity for it, which carve_fx_held reports back.
typedef struct CarveFxSnippet {
    const float* audio;
    int frames;
    int id;
    double sample_rate;
    double hz;
    const void* handle;
} CarveFxSnippet;

// The UTAU singer's snippets for the next block -- the ones its triggers name
// that are ready -- and its live-note recording (null for none), before the
// block. The port reads a view for as long as carve_fx_held reports its
// handle, and the caller keeps its audio alive until then. Room for 1024
// snippets a block. Audio thread: no allocation. A type without snippets
// ignores them.
void carve_fx_set_snippets (CarveFx*, const CarveFxSnippet* snippets, size_t count, const CarveFxSnippet* live);

// The Kick Designer's kick (GabberKickKernel::KickView), rendered off the
// audio thread from its patch: `frames` mono samples at `sample_rate`.
// `handle` is the host's identity for it, which carve_fx_held reports back.
typedef struct CarveFxKick {
    const float* samples;
    int frames;
    double sample_rate;
    const void* handle;
} CarveFxKick;

// The Kick Designer's newest kick, before the block that may play it: null
// for none yet (a note plays nothing). A hit plays on from the kick it began
// with; the caller keeps each kick alive while carve_fx_held reports its
// handle, and the newest until it hands another. Audio thread: no
// allocation. A type without a kick ignores it.
void carve_fx_set_kick (CarveFx*, const CarveFxKick* kick);

// After a block: the handle of every view a voice still reads (a snippet,
// a kick), one per voice, at most `capacity` into `out`; returns how many. Audio thread.
size_t carve_fx_held (const CarveFx*, const void** out, size_t capacity);

// What the effect publishes for its editor after a block (the C++ kernel's
// Shared meters): copies at most `capacity` values into `out`, returns how
// many it has (none after a block it had nothing to report from). Audio
// thread, after carve_fx_process_block.
size_t carve_fx_meters (const CarveFx*, float* out, size_t capacity);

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
