// A song handed to carve-core as plain structs rather than as JSON text
// (src/ffi_song.rs; keep the two in step). The host fills a CarveSongDesc
// pointing into its own arrays and strings; carve_song_new copies all of it
// into a song, so they may go as soon as it returns. Strings are UTF-8 and
// NUL-terminated; a null string is a key the song leaves out.
//
// The song is the one a JSON song (src/song.rs) would be, number for number:
// the plain numbers (beats, dB, pans, seconds of a clip) are turned into what
// juce::JSON's 15 decimals and serde_json's parse made of them, as when the
// host wrote JSON; a native plugin's settings and inputs, which it wrote
// with all their digits, are taken exact.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "carve_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarveSong CarveSong;

// A MIDI message at a beat from its clip's start: `size` bytes from `offset`
// in the clip's midi_bytes.
typedef struct CarveMidiEvent
{
    double beat;
    uint32_t offset;
    uint32_t size;
} CarveMidiEvent;

typedef struct CarveNote
{
    double beat, length;
    uint8_t note, velocity;
} CarveNote;

typedef struct CarveClip
{
    double start, length;   // beats
    int has_loop;
    double loop_beats;
    const CarveNote* notes;
    size_t num_notes;
    const CarveMidiEvent* midi;
    size_t num_midi;
    const uint8_t* midi_bytes;
    size_t num_midi_bytes;
} CarveClip;

// A fader's or pan's point: beats, and the float value and curve widened.
typedef struct CarveCurvePoint
{
    double beat, value, curve;
} CarveCurvePoint;

typedef struct CarveAudioClip
{
    double start;    // beats
    double length;   // seconds
    double offset;   // seconds into the file
    const char* file;
} CarveAudioClip;

typedef struct CarveSend
{
    const char* to;   // a return's id
    double gain_db;
} CarveSend;

// A native plugin's automated parameter: points in seconds, exact.
typedef struct CarveAutomationPoint
{
    double seconds, value, curve;
} CarveAutomationPoint;

typedef struct CarveAutomationCurve
{
    uint32_t param;
    double start, end;   // the parameter's range
    const CarveAutomationPoint* points;
    size_t num_points;
} CarveAutomationCurve;

#define CARVE_PLUGIN_SILENCE 0
#define CARVE_PLUGIN_HOSTED 1
#define CARVE_PLUGIN_NATIVE 2

// An instrument or an effect: { "type": "silence" | "hosted" | "native", ... }
// as src/native.rs and src/instruments/hosted.rs read it.
typedef struct CarvePluginSpec
{
    int kind;
    const char* plugin;      // a native one's type
    const char* generator;   // an instrument's, or a generator's effect's owner
    const char* effect;
    const char* bus;         // a group's or return's effect's owner
    const char* sidechain;
    int has_wires;           // num_wires pairs (source, the effect's channel)
    const int32_t* wires;
    size_t num_wires;
    const double* inputs;    // none when num_inputs is 0
    size_t num_inputs;
    const CarveAutomationCurve* automation;
    size_t num_curves;
    int has_tempo;           // num_tempo pairs (seconds, bpm)
    const double* tempo;
    size_t num_tempo;
    const double* events;    // a Ducker's triggers: pairs (seconds, seconds a beat)
    size_t num_events;
    const char* patch_json;  // the type's patch, as its table writes it, or null
} CarvePluginSpec;

typedef struct CarveTrackDesc
{
    const char* id;
    const char* name;
    CarvePluginSpec instrument;
    double volume_db, pan;
    int mute;
    const CarveClip* clips;
    size_t num_clips;
    const CarvePluginSpec* effects;
    size_t num_effects;
    const CarveCurvePoint* volume_automation;
    size_t num_volume_points;
    const CarveCurvePoint* pan_automation;
    size_t num_pan_points;
    const CarveAudioClip* audio_clips;
    size_t num_audio_clips;
    const char* group;   // null: straight to the master
    const CarveSend* sends;
    size_t num_sends;
} CarveTrackDesc;

#define CARVE_PAN_LAW_SONG (-1)
#define CARVE_PAN_LAW_EQUAL_POWER 0
#define CARVE_PAN_LAW_LINEAR 1

typedef struct CarveBusDesc
{
    const char* id;
    const char* name;
    double volume_db, pan;
    int mute;
    int pan_law;   // CARVE_PAN_LAW_SONG for the song's
    const CarvePluginSpec* effects;
    size_t num_effects;
} CarveBusDesc;

typedef struct CarveSongDesc
{
    double bpm, sample_rate, tail, master_volume_db;
    int pan_law;
    const double* tempo_changes;   // num_tempo_changes pairs (beat, bpm)
    size_t num_tempo_changes;
    const CarveTrackDesc* tracks;
    size_t num_tracks;
    const CarveBusDesc* groups;
    size_t num_groups;
    const CarveBusDesc* returns;
    size_t num_returns;
    const CarvePluginSpec* master_effects;
    size_t num_master_effects;
} CarveSongDesc;

// The song, copied; NULL with `err` filled if carve-core would not play it.
// Any thread.
CarveSong* carve_song_new (const CarveSongDesc*, char* err, size_t err_len);
void carve_song_free (CarveSong*);

// carve_engine_load, carve_analysis_new and carve_preview_new for such a
// song (which stays the caller's).
int carve_engine_load_song (CarveEngine*, const CarveSong*, char* err, size_t err_len);
CarveAnalysis* carve_analysis_new_song (const CarveSong*, const CarveInstrumentHost* host, char* err, size_t err_len);
CarvePreview* carve_preview_new_song (const CarveSong*, const char* effect_id, const char* overlay_track_id,
                                      const CarveInstrumentHost* host, char* err, size_t err_len);

// For the host's checks. 1 when the song is the very one `json` is (number
// for number), 0 with `err` saying where not, -1 on an error.
int carve_song_matches_json (const CarveSong*, const char* json, char* err, size_t err_len);
// What a number written by juce::JSON and read back became (see above), and
// a JSON number as carve-core reads one (NaN if it is not one).
double carve_song_through_json (double);
double carve_song_read_json_number (const char*);

#ifdef __cplusplus
}
#endif
