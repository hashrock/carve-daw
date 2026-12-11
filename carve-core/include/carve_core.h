// carve-core's C interface: song playback on the default output device.
// Implemented in src/ffi.rs; keep the two in step.
//
// Threading: call every function from one thread (the UI's). The audio runs
// on the device's own thread and is never blocked by these calls.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CarvePlayer CarvePlayer;

typedef struct CarveStatus
{
    double position_seconds;
    double end_seconds;
    double sample_rate;
    double peak_load;      // highest callback load since the last call; 1.0 = a dropout
    int playing;
    uint32_t buffer_frames;
    uint64_t callbacks;
    uint64_t overruns;     // callbacks that took longer than their audio lasts
    uint64_t device_errors;
} CarveStatus;

// Null on failure, with the reason in err. buffer_frames 0: the device's default.
CarvePlayer* carve_player_open (const char* song_json, uint32_t buffer_frames, char* err, size_t err_len);

// Swap the song while it plays, keeping the position (in beats) and every track
// whose id is unchanged, with what it is sounding. 0 on success.
int carve_player_load (CarvePlayer*, const char* song_json, char* err, size_t err_len);

int carve_player_play (CarvePlayer*);
int carve_player_stop (CarvePlayer*);
int carve_player_seek (CarvePlayer*, double seconds);
int carve_player_set_loop (CarvePlayer*, double start_seconds, double end_seconds);   // end <= start: off

// Also frees memory the audio thread let go of: call it from a UI timer.
int carve_player_status (CarvePlayer*, CarveStatus* out);

void carve_player_close (CarvePlayer*);

#ifdef __cplusplus
}
#endif
