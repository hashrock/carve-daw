#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_graphics/juce_graphics.h>

#include "VideoEncoder.h"

// What every encoder does the same way, whatever writes the file: drawing a
// frame, reading the mixdown back, and how far along it is.
namespace carve::app::video
{

constexpr int fps = visual::videoFps;

// How many frames the video is: the job's range, which is at least one, and
// the logo when it ends with that.
int totalFramesFor (const VideoEncodeJob&);

// The silence under the logo.
double silenceAfter (const VideoEncodeJob&);

// Where frame `frame` is shown, in whole units of `unitsPerSecond` (100 ns
// for Media Foundation). From the frame number each time, so the rounding
// does not add up.
std::int64_t frameTime (int frame, std::int64_t unitsPerSecond);

// The bar: the pictures are most of the work, the sound the rest.
float progressFor (int frame, int totalFrames, std::int64_t sample, std::int64_t totalSamples);

// One frame of the song at a time, into a canvas that is reused. A juce ARGB
// image is BGRA in memory on every little-endian machine, top row first,
// which is what every encoder here is handed.
class FrameRenderer
{
public:
    explicit FrameRenderer (const VideoEncodeJob&);

    // The frame `frameIndex` frames into the range.
    const juce::Image& render (int frameIndex);

private:
    void renderSong (juce::Graphics&, juce::Rectangle<float> area, double seconds);

    // What a spectrum on the frame at `seconds` shows: the mixdown there.
    visual::SpectrumLevels spectrumOf (double seconds);

    const VideoEncodeJob& job;
    juce::Image canvas;

    // Opened for the first frame that shows a spectrum.
    juce::AudioFormatManager formats;
    std::unique_ptr<juce::AudioFormatReader> sound;
    bool soundLookedFor = false;
};

// The mixdown and any silence after it, read from the start in blocks,
// interleaved.
class MixdownReader
{
public:
    explicit MixdownReader (const juce::File&, double silentSeconds = 0.0);

    bool isOpen() const  { return reader != nullptr; }
    double getSampleRate() const;
    int getNumChannels() const  { return channels; }   // 1 or 2
    std::int64_t getTotalSamples() const;    // with the silence
    std::int64_t getSilentSamples() const  { return silent; }
    std::int64_t getPosition() const  { return position; }
    bool isFinished() const  { return position >= getTotalSamples(); }

    // Up to `maxFrames` more, interleaved into `out` (resized to fit).
    // Returns the frames read, zero at the end.
    int read (std::vector<float>& out, int maxFrames);
    int read (std::vector<std::int16_t>& out, int maxFrames);

private:
    int readBlock (int maxFrames);

    juce::AudioFormatManager formats;
    std::unique_ptr<juce::AudioFormatReader> reader;
    int channels = 1;
    std::int64_t position = 0, silent = 0;
    juce::AudioBuffer<float> block;
};

} // namespace carve::app::video
