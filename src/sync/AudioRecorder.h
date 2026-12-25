#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "sync/CoreRender.h"

namespace carve::sync
{

// Records what comes in from a microphone or an instrument to a WAV file,
// and works out where in the song it was played.
//
// The audio thread only copies into a ring; a thread of this class's own
// writes the file, whose header is kept right as it grows, so a take is there
// to be opened even if the app never gets to finish it.
//
// Where a take goes. The player hears the song through the output device and
// what they play reaches the file through the input device, each late by its
// own amount. Two ways to undo that:
//
//  - Alignment::hostTime, for an input opened apart from the output (the
//    Mac): both devices stamp their blocks with the one clock of the machine,
//    when a block's first sample came in or goes out. What is heard and what
//    is captured at one moment belong together, whatever the two devices'
//    block sizes are. Only what lies between those stamps and the air is left
//    to take off (`latencySeconds`: the devices' own, without their buffers).
//  - Alignment::sameBlock, for one device opened both ways (iPhone, iPad): a
//    block comes in as one goes out, and `latencySeconds` is the whole way
//    round, buffers and all.
class AudioRecorder final : public PlaybackTap
{
public:
    enum class Alignment { hostTime, sameBlock };

    struct Setup
    {
        juce::File file;
        double rate = 0.0;        // the input device's
        int numChannels = 1;      // 1 or 2: the first of the input's
        Alignment alignment = Alignment::hostTime;
        double latencySeconds = 0.0;
    };

    struct Take
    {
        juce::File file;
        double seconds = 0.0;
        // Where in the song, in seconds, the file's first sample was played.
        // Before 0 when it was running before the song was. None when the
        // song never played, or its device gave nothing to place it by.
        std::optional<double> songAtStart;
        double lostSeconds = 0.0;   // silence in the place of what the disk was too slow for
        bool clipped = false;       // reached full scale
        bool complete = true;       // false: the disk stopped taking it part way
    };

    AudioRecorder();
    ~AudioRecorder() override;

    // The message thread's. Records from the next block that comes in.
    juce::Result start (const Setup&);
    bool isRecording() const  { return writing != nullptr; }
    // Seconds taken so far, and whether the file can take no more.
    double getSeconds() const;
    bool hasFailed() const;
    // Ends the take: everything that came in by now is in the file.
    std::optional<Take> finish();

    // The loudest sample on `channel` since the last look, recording or not.
    float takePeak (int channel);

    // The audio thread's: a block from an input opened apart from the output.
    // `hostTimeNs`: when its first sample came in, negative if not said.
    void input (const float* const* inputs, int numInputs, int numSamples, double hostTimeNs) noexcept;
    // CorePlayback's, with what came in when the device is opened both ways.
    void blockPlayed (const Block&) noexcept override;

private:
    class Writing;

    void note (const float* const* inputs, int numInputs, int numSamples) noexcept;

    std::array<std::atomic<float>, 2> peaks {};
    std::int64_t lastSongEnd = -1;   // blockPlayed's
    // The audio threads try theirs and go without; the message thread holds
    // both, only to put a take in place or take it away. One each: the two
    // devices' threads must not make each other miss a block.
    juce::SpinLock inputLock, playedLock;
    std::unique_ptr<Writing> replace (std::unique_ptr<Writing>);
    std::unique_ptr<Writing> writing;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioRecorder)
};

// Where a take goes on the playlist, recorded from `startSeconds` of the song:
// the clip starts there and plays the file from where that was heard, so what
// was played ahead of it is still in the file. One that began later (the input
// was slow to open) starts where it began. None when it cannot be placed, or
// ended before the song got there.
struct TakePlacement
{
    double startSeconds = 0.0, offsetSeconds = 0.0, lengthSeconds = 0.0;
};
std::optional<TakePlacement> placeTake (const AudioRecorder::Take&, double startSeconds, double manualOffsetSeconds = 0.0);

} // namespace carve::sync
