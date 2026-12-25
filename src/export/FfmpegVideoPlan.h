#pragma once

#include <optional>

#include <juce_core/juce_core.h>

// How a video is written by an ffmpeg that is not ours (VideoEncoderFfmpeg):
// which of its encoders to use, and the command line. Kept apart from the
// running of it, and free of everything but juce_core, so the tests can
// check both against an ffmpeg's listing without one being installed.
namespace carve::app::ffmpeg
{

struct Plan
{
    juce::String formatName;     // "MP4 video (H.264 / AAC)"
    juce::String extension;      // ".mp4"
    juce::String muxer;          // ffmpeg's -f: "mp4", "webm"
    juce::StringArray videoArguments;
    juce::String audioEncoder;   // "aac", "libopus"
    int audioBitrateStereo = 0;  // kbit/s; half of it for mono
    bool audioNeeds48k = false;  // Opus takes nothing else
};

// The encoder names in what `ffmpeg -hide_banner -encoders` prints: the
// second word of each line whose first is a block of capability flags
// ("V....D libx264  libx264 H.264 / AVC ...").
juce::StringArray parseEncoders (const juce::String& listing);

// The best this ffmpeg can do, or nothing:
//   H.264 (libx264, else libopenh264) and AAC in an MP4 -- what every phone,
//   browser and social site plays;
//   else VP9 and Opus in a WebM -- browsers and YouTube, not every site.
// Fedora's ffmpeg-free, for one, has libopenh264 and no libx264.
std::optional<Plan> choosePlan (const juce::StringArray& encoders);

struct Job
{
    int width = 0, height = 0, fps = 0;
    juce::File audioFile;
    int audioChannels = 2;
    std::int64_t silentSamples = 0;   // after it, at its own rate
    juce::File output;
};

// The arguments after the program's own name. The video arrives on stdin as
// raw BGRA frames, top row first; the sound is the mixdown file, and any
// silence after it.
juce::StringArray buildArguments (const Plan&, const Job&);

} // namespace carve::app::ffmpeg
