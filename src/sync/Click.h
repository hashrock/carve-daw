#pragma once

#include <cstdint>
#include <vector>

#include "model/SongModel.h"
#include "sync/TempoMap.h"

namespace carve::sync
{

// A click on the beats: over a bar counted in before the song, and along with
// it. The device's alone (CorePlayback mixes it in after the song), so nothing
// rendered or exported ever has it.
//
// On the song's beats as they are heard, not as they are rendered: a song
// whose effects look ahead is that much late, and so is its click.
class Click
{
public:
    struct Beat
    {
        std::int64_t sample = 0;
        bool isBar = false;
    };

    struct Beats
    {
        std::vector<Beat> song;    // by the song's samples; empty: no metronome
        std::vector<Beat> count;   // by samples from when counting began
    };

    // The beats of ten minutes and more from `fromBeat`, and those of `bars`
    // counted in before it at the tempo there. Message thread.
    static Beats beatsOf (const model::Song&, const TempoMap&, double fromBeat, double rate, bool metronome, int countInBars);
    static double countInSeconds (const model::Song&, const TempoMap&, double fromBeat, int bars);

    explicit Click (double sampleRate) : rate (sampleRate) {}

    // The audio thread's (or with it kept out).
    void setBeats (Beats* b)  { beats = b; }   // not owned
    // Adds to a block that ends at `songEnd` of the song (-1: stopped) with
    // `counting` samples of count-in still to go (0: none).
    void process (float* left, float* right, int numSamples, std::int64_t songEnd, std::int64_t counting) noexcept;

private:
    void clicksBetween (const std::vector<Beat>&, std::int64_t from, std::int64_t to, int offset,
                        float* left, float* right, int numSamples) noexcept;
    void render (float* left, float* right, int from, int to) noexcept;

    const double rate;
    const Beats* beats = nullptr;
    std::int64_t lastSongEnd = -1;
    std::int64_t counted = -1;   // into the count; -1 when there is none
    int age = -1;                // of the click sounding, in samples
    bool ageIsBar = false;
};

} // namespace carve::sync
