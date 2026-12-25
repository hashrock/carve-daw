// carve-core's playback for a host that runs the audio device itself (as
// carve-daw does through JUCE), and the hook that lets carve-core play
// instruments the host provides (VST3, AU...). See src/ffi_engine.rs and
// src/instruments/hosted.rs; keep the three in step.
//
// Each engine (carve_engine_new, carve_analysis_new, carve_preview_new) is
// given its own CarveInstrumentHost, copied; its `context` must outlive the
// engine. Two engines in one process (playback, and an export or analysis
// made meanwhile) each call their own host's context.
//
// Threads: carve_engine_process on the audio thread, everything else on one
// UI thread. The host's create, prepare and destroy are called on that UI
// thread, its render on the audio thread.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "carve_vocal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveEngine CarveEngine;
typedef struct CarveEngineAudio CarveEngineAudio;

// One whole MIDI message of `size` bytes (a note, a controller, a SysEx
// F0 ... F7) at a sample offset. `data` is valid for the render call only.
// An instrument that is not external is also sent F0 7D 43 48 F7 after a
// stop's or a seek's releases: the song's sounds that no release ends (a
// singer's sung notes) end there (src/event.rs's Event::Halt).
typedef struct CarveHostEvent
{
    uint32_t offset;
    uint32_t size;
    const uint8_t* data;
} CarveHostEvent;

// A native effect's or instrument's meters ({ "type": "native", ... },
// src/native.rs): what
// it reports after each block, `counts[n % CARVE_METER_RECORDS]` values in
// `values[n % CARVE_METER_RECORDS]` for the nth report, `written` stored
// (release) after the record it completes. One writer, the audio thread;
// the host reads it on its own (every member as an atomic, relaxed but for
// `written`, acquire), and loses the oldest when it falls the ring behind.
#define CARVE_METER_RECORDS 256
#define CARVE_METER_VALUES 160
typedef struct CarveMeterRing
{
    uint64_t written;
    uint32_t counts[CARVE_METER_RECORDS];
    float values[CARVE_METER_RECORDS][CARVE_METER_VALUES];
} CarveMeterRing;

// The notes a native instrument is handed, for its window's pads to light
// (carve-daw's NoteMonitorKernel::Shared): per key, how often it was struck
// and whether it is held. Written by the audio thread (atomics, relaxed), read
// by the host on its own.
typedef struct CarveNoteMonitor
{
    uint32_t hits[128];
    uint8_t held[128];   // atomic bools
} CarveNoteMonitor;

// A snippet of audio the host prepares as a song plays (carve-daw's UTAU
// singer synthesises each note on a worker; its live-note recording), as a
// native instrument reads it: `ready` (an atomic bool) is set, with release,
// once `audio` is written, and nothing in it changes after. `playing` (an
// atomic int) counts the voices reading it: the instrument adds itself
// before it reads and takes itself off when it no longer does, and the host
// frees nothing whose count is above 0 (nor anything it unpublished less
// than a few seconds ago, which the instrument may have looked up but not
// yet counted itself on).
typedef struct CarveSnippetHead
{
    uint8_t ready;
    int32_t playing;
    const float* audio;   // mono, `frames` long; NULL when empty
    int32_t frames;
    double sample_rate;
    double hz;            // the live-note recording's pitch, 0 if unknown; 0 for a note
} CarveSnippetHead;

// Where a native instrument looks its snippets up, each block: `count`
// atomic pointers (by the id a trigger names, NULL for none), each `head_offset`
// bytes before its CarveSnippetHead; and an atomic pointer to the live-note
// recording's head (NULL for none). The host publishes into it as its
// workers finish, while the instrument plays.
typedef struct CarveSnippetTable
{
    void* const* slots;
    size_t count;
    size_t head_offset;
    const CarveSnippetHead* const* live;
} CarveSnippetTable;

// A plan the Modelled Voice's singer made ahead for one note: `count`
// events relative to the note, and how far ahead of the note its trigger
// is. Written whole before the host puts it in its table; never changed
// after.
typedef struct CarvePlanHead
{
    const CarveVocalEvent* events;
    int32_t count;
    double lead_sec;
} CarvePlanHead;

// The live lyric live keys sing a mora at a time: `count` moras, and a
// number made new each time the host replaces it, so the next key starts
// from its first mora.
typedef struct CarveLiveLyric
{
    uint32_t serial;
    int32_t count;
    CarveMora moras[64];
} CarveLiveLyric;

// Where a native Modelled Voice finds its plans, each trigger: `count`
// atomic pointers (by the id a trigger names, NULL for none), each
// `head_offset` bytes before its CarvePlanHead; and an atomic pointer to
// the live lyric (NULL for none). The host replaces a plan or the lyric
// whole while the song plays, and frees the old one only seconds later:
// the instrument copies a plan into its voice in the block that triggers
// it, and reads a lyric's mora when a key is pressed.
typedef struct CarvePlanTable
{
    void* const* slots;
    size_t count;
    size_t head_offset;
    const CarveLiveLyric* const* live;
} CarvePlanTable;

// What the host hands a native effect or instrument when it is made
// (`bind`). Every pointer stays valid until `unbind`.
typedef struct CarveNativeBinding
{
    // The parameters' live values, in the order of the effect's table: atomic
    // floats the host writes whenever they change, the effect reads every
    // block.
    const float* values;
    size_t num_values;
    // Playback's transport flag (an atomic bool), read every block; NULL for
    // a render, which always plays.
    const void* playing;
    // Non-zero for a render (an export, an analysis, a preview).
    int32_t rendering;
    // Where its meters go; NULL when nobody reads them.
    CarveMeterRing* meters;
    // Values it reads beside its audio that are not parameters (an
    // instrument's switches), live: atomic floats the host writes whenever
    // they change, read every block. NULL: the spec's "inputs", if any.
    const float* inputs;
    size_t num_inputs;
    // An instrument whose window shows pads (a drum kit's): where the notes
    // it is handed are counted. NULL for the rest.
    CarveNoteMonitor* notes;
    // An instrument that plays snippets the host prepares as it goes (the
    // UTAU singer): where it finds them. NULL for the rest.
    const CarveSnippetTable* snippets;
    // An instrument that sings plans the host makes ahead (the Modelled
    // Voice): where it finds them, and its live lyric. NULL for the rest.
    const CarvePlanTable* plans;
} CarveNativeBinding;

// A file's audio as the host decoded it, lent to a native instrument
// (`lend_audio`): `frames` samples at `left` and `right` (the left again for
// a mono file), at the file's rate. `audio` is its identity: the same
// decoded audio lent twice has the same one.
typedef struct CarveLentAudio
{
    const float* left;
    const float* right;
    const void* audio;
    double sample_rate;
    int32_t frames;
} CarveLentAudio;

struct CarveFxFont;

// What a track with { "type": "hosted", ... } plays: the host's own
// instruments. `create` gets the instrument's whole spec as JSON.
typedef struct CarveInstrumentHost
{
    void* context;
    void* (*create) (void* context, const char* spec_json, char* err, size_t err_len);
    void (*prepare) (void* instance, double sample_rate, uint32_t max_block);
    // Writes (not adds) num_samples to both channels.
    void (*render) (void* instance, const CarveHostEvent* events, size_t num_events,
                    float* left, float* right, uint32_t num_samples);
    void (*destroy) (void* instance);
    // Samples the instance delays its output by, once prepared (a
    // limiter's lookahead): the other tracks are delayed to match.
    uint32_t (*latency) (void* instance);
    // An effect with a sidechain input (its spec's "sidechain" names the
    // track): processes left and right in place, hearing the source track's
    // side_left and side_right too. May be NULL; render is used then.
    void (*render_sidechain) (void* instance, float* left, float* right,
                              const float* side_left, const float* side_right, uint32_t num_samples);
    // Before every render, on the audio thread: the song sample (at the
    // prepared rate) the render's first sample is at. It plays straight on
    // from the last render except after a seek or a loop's jump. May be
    // NULL: the host counts samples itself then, right only for a render
    // that never jumps (an export).
    void (*locate) (void* instance, int64_t sample);
    // Once, after create: non-zero when the instance runs someone else's
    // code (a VST3 or AU), which may allocate on the audio thread. Debug
    // builds of carve-core abort on an allocation on the audio thread
    // anywhere else, Carve's own plugins included. May be NULL: every
    // instance counts as external then.
    int (*external) (void* instance);
    // A native effect or instrument ({ "type": "native", ... }; an
    // instrument's spec has no "effect"): the live values of the parameters
    // of the plugin its spec names, and where its meters go, filled into
    // `out`, kept until unbind (where it is made and freed). NULL when the
    // host has no such plugin: an effect passes its input through, an
    // instrument is silent. bind may be NULL: native plugins then play their
    // spec's "params".
    void* (*bind) (void* context, const char* spec_json, CarveNativeBinding* out);
    void (*unbind) (void* binding);
    // How late an effect's input is in the song, in samples (the latency of
    // what comes before it and its own): what its automation and the time it
    // is told trail the song by. Once prepared, and again on the audio thread
    // when a new version of the song takes the effect over: it only stores
    // the number. May be NULL.
    void (*set_delay) (void* instance, int64_t samples);
    // What a native instrument builds from its patch may be the host's to
    // lend (src/native.rs): a file's audio as it decoded it, an SF2 font as
    // it loaded it (`out` as carve_effects.h's CarveFxFont). Lent, not
    // copied: one copy in memory, shared with whatever else uses it. Called
    // off the audio thread, where patches are built; `out` stays valid until
    // the handle returned is given back with `release`, also off the audio
    // thread. NULL: nothing to lend (no such file, one it cannot read). Any
    // of the three may be NULL: native instruments then play without.
    void* (*lend_audio) (void* context, const char* path, CarveLentAudio* out);
    void* (*lend_font) (void* context, const char* path, struct CarveFxFont* out);
    void (*release) (void* handle);
    // A break slicer's loop, lent as `lend_audio` lends a sound: the file as
    // the host's slicer reads loops (always two channels, the left again for
    // a mono file; nothing for one longer than a loop can be), shared with
    // the slicer's window. May be NULL.
    void* (*lend_loop) (void* context, const char* path, CarveLentAudio* out);
    // An SFZ instrument, as the host read the .sfz and decoded its samples,
    // laid out for the player (`out` as carve_effects.h's CarveFxSfz), shared
    // with the player's window. Lent as `lend_font` lends a font. May be NULL.
    void* (*lend_sfz) (void* context, const char* path, struct CarveFxSfz* out);
} CarveInstrumentHost;

// *audio receives the audio half, for the device callback. `host` makes the
// songs' hosted instruments and effects (NULL: such a song is refused).
CarveEngine* carve_engine_new (double sample_rate, const CarveInstrumentHost* host, CarveEngineAudio** audio);
int carve_engine_load (CarveEngine*, const char* song_json, char* err, size_t err_len);
// How long the last load took, in ms (any pointer may be NULL): reading the
// song, preparing its arrangement, handing it to the audio half.
void carve_engine_load_times (CarveEngine*, double* read, double* prepare, double* replace);
// The next load takes over nothing from the song playing now: every
// instrument and effect is made anew. For another document, whose tracks may
// share ids with this one's (the same file opened again, or a copy).
void carve_engine_start_over (CarveEngine*);
int carve_engine_set_playing (CarveEngine*, int playing);
// Plays once `seconds` have gone by, to the sample: a count-in. Nothing if it
// plays already; a stop before then takes it back.
int carve_engine_play_after (CarveEngine*, double seconds);
// Samples of it still to go after the last block. The audio thread.
int64_t carve_engine_audio_counting (const CarveEngineAudio*);
// Playback to `seconds` into the song, releasing what sounds.
int carve_engine_seek (CarveEngine*, double seconds);
// Loops start..end (seconds) while `looping` is not 0, else plays straight
// through. -1 for a loop shorter than a sample.
int carve_engine_set_loop (CarveEngine*, int looping, double start, double end);
// A key played live into the loaded song's track `track_id` (a generator's
// id) at the audio half's next block, playing or not: struck at `velocity`
// (1..127), released at 0. Held until released, through stops, seeks and
// new versions of the song. 0 when sent, 1 when there is no such track, -1
// on error.
int carve_engine_live_note (CarveEngine*, const char* track_id, int note, int velocity);
// The loudest sample on each side of the loaded song's track `id` (a
// generator's id), bus ("group:" or "return:", then its id) or "master" since
// the last call for it: what its meter shows. Tracks after their faders (a
// muted one is left out: 1), busses after theirs, the master as it leaves. 0 with the
// peaks, 1 when the song has no such thing, -1 on error.
int carve_engine_take_peaks (CarveEngine*, const char* id, float* left, float* right);
// 1 while the audio half plays, as of its last block.
int carve_engine_is_playing (CarveEngine*);
// Where the sound leaving now is in the song, in seconds: what a playhead
// shows (the rendered position less the output's latency, held at a start or
// a jump until its sound arrives). Also frees what the audio half let go of.
// Call it from a UI timer.
double carve_engine_position (CarveEngine*);
// Samples the loaded song's output lags it by (its effects' latency, as
// compensated): an export drops this many from its start.
uint32_t carve_engine_latency (CarveEngine*);
void carve_engine_process (CarveEngineAudio*, float* left, float* right, uint32_t num_samples);
// Where in the song, in samples, the sound the last carve_engine_process ended
// with is; -1 while stopped. The audio thread.
int64_t carve_engine_audio_heard (const CarveEngineAudio*);
void carve_engine_free (CarveEngine*);
// Only once the device can no longer call carve_engine_process with it.
void carve_engine_audio_free (CarveEngineAudio*);

// Mix analysis (src/ffi_analysis.rs): the song rendered with every track's
// stem, then where tracks and the master clip and which tracks share a low
// band (src/analysis.rs). carve_analysis_new prepares the song (the host's
// create and prepare run in it) and carve_analysis_free destroys its
// instruments, both on the UI thread; carve_analysis_run, once, renders and
// measures on any thread and returns the report as JSON, to free with
// carve_string_free (or NULL with err filled). `cancel` as for
// carve_preview_run. `host` as for carve_engine_new.
typedef struct CarveAnalysis CarveAnalysis;
CarveAnalysis* carve_analysis_new (const char* song_json, const CarveInstrumentHost* host, char* err, size_t err_len);
char* carve_analysis_run (CarveAnalysis*, const int32_t* cancel, char* err, size_t err_len);
void carve_analysis_free (CarveAnalysis*);
void carve_string_free (char*);

// Re-rendering from the dry signals: what each track's instrument and audio
// clips made, before its effects. Before an analysis runs,
// carve_analysis_capture_dry has it keep them; after, carve_analysis_take_dry
// hands them over (NULL if none were kept). Another analysis of the same
// song (its effects' or faders' settings may differ, not its notes or
// tracks) given them by carve_analysis_replay_dry before it runs plays them
// in place of the instruments: only effects, faders and the mix render, and
// with the same settings the same bits come out. A CarveDry may serve any
// number of analyses, one at a time or at once; free it after the last.
//
// A CarveDry also holds each track's signal after its fader, from the render
// that made it. carve_analysis_replay_changed re-renders only the tracks whose
// `changed` byte is not 0 (in the stems' order), and those whose sidechains
// hear one of them; the rest are copied, and their stems are not measured
// again either: their measurements from that render are reused. Mark every
// track whose effects or fader differ from that render's, or a stale copy
// plays. Returns how many
// tracks re-render, or -1. After a replay, carve_analysis_take_dry hands over
// the same dry signals with the new signals after the faders: swap it in
// for the next replay.
typedef struct CarveDry CarveDry;
int carve_analysis_capture_dry (CarveAnalysis*);
CarveDry* carve_analysis_take_dry (CarveAnalysis*);
int carve_analysis_replay_dry (CarveAnalysis*, const CarveDry*, char* err, size_t err_len);
int carve_analysis_replay_changed (CarveAnalysis*, const CarveDry*, const uint8_t* changed, size_t count,
                                   char* err, size_t err_len);
void carve_dry_free (CarveDry*);

// 1 when an audio clip can play this file (UTF-8) as it is: a WAV of a kind
// carve-core reads, judged by its headers. A song with a clip of any other
// file is refused. Any thread but the audio one.
int carve_wav_readable (const char* path);

// After carve_analysis_run, the signals it measured, valid until the
// analysis is freed: stem `index` (in the report's track order), or the
// master's mix for index SIZE_MAX. 0 on success.
int carve_analysis_stem (const CarveAnalysis*, size_t index, const float** left, const float** right, size_t* length);

// A CarveDry's track `index` lines up with stem `index` sample for sample
// (it may run longer). It is kept without its silent blocks, so it is read
// by copying: `count` samples from `from` into each of `left` and `right`,
// zeros past its end. carve_dry_bytes: what the CarveDry holds, dry signals
// and signals after the faders together. 0 on success.
int carve_dry_length (const CarveDry*, size_t index, size_t* length);
int carve_dry_read (const CarveDry*, size_t index, size_t from, float* left, float* right, size_t count);
size_t carve_dry_bytes (const CarveDry*);

// The look-ahead preview (src/ffi_preview.rs, src/preview.rs): what one
// effect hears, rendered ahead of time for its editor. carve_preview_new
// takes the song as carve_analysis_new does, the effect's id (an effect
// spec's "effect") and a track id to show beside it (NULL for none), and
// rewrites the song to play only what reaches that effect; the host's
// create and prepare run in it, as its destroy runs in carve_preview_free,
// on whichever thread calls them. carve_preview_run renders song samples
// [from, to) -- to 0 for the song's end -- on any thread (0, or -1 with err
// filled); `cancel`, if not NULL, is read between blocks, and once non-zero
// the render ends with -1 and err "cancelled". Then carve_preview_signal
// hands out signal `which` -- 0 what the effect hears, 1 the track beside it, 2
// what its detector hears on a sidechain, the source's channels summed along
// the wires (1 and 2 are 0 samples long when there is none) -- mono from song sample `start`, at
// the song's rate; valid until the preview is freed. `host` as for
// carve_engine_new.
typedef struct CarvePreview CarvePreview;
CarvePreview* carve_preview_new (const char* song_json, const char* effect_id, const char* overlay_track_id,
                                 const CarveInstrumentHost* host, char* err, size_t err_len);
int carve_preview_run (CarvePreview*, uint64_t from, uint64_t to, const int32_t* cancel, char* err, size_t err_len);
int carve_preview_signal (const CarvePreview*, int which, const float** data, size_t* length, double* sample_rate,
                          uint64_t* start);
void carve_preview_free (CarvePreview*);

#ifdef __cplusplus
}
#endif
