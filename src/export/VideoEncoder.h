#pragma once

#include <atomic>
#include <functional>
#include <optional>

#include <juce_core/juce_core.h>

#include "visual/VisualRenderer.h"

namespace carve::app
{

// The song as a video: the video tracks' pictures, drawn frame by frame
// exactly as the Video window draws them, with a mixdown already rendered to
// a file as the sound. H.264 and AAC in an MP4 wherever there is a way to
// write one:
//
//   Mac, iPad   AVFoundation (VideoEncoderApple.mm)
//   Windows     Media Foundation's Sink Writer (VideoEncoderWindows.cpp),
//               absent from the N editions without the Media Feature Pack
//   Linux       the ffmpeg on the PATH, run as a separate program
//               (VideoEncoderFfmpeg.cpp); VP9 and Opus in a WebM when that
//               ffmpeg has no H.264 encoder
//
// See docs/video-export-xplat.md for why each.
struct VideoFormat
{
    juce::String name;        // for the format menu: "MP4 video (H.264 / AAC)"
    juce::String extension;   // with its dot: ".mp4"
};

// What this machine can write, or nothing. Looked for once (it may start a
// program, or ask the system for its encoders) and remembered after.
std::optional<VideoFormat> getVideoFormat();

inline bool canEncodeVideo()  { return getVideoFormat().has_value(); }

// When there is no format: what the user could do about it ("Install ffmpeg
// to export video"), or empty where there is nothing to do and the export
// should not mention video at all.
juce::String getVideoUnavailableReason();

struct VideoEncodeJob
{
    juce::File audioFile;          // the mixdown, from the start of the range
    juce::File destination;        // the video file, replaced
    visual::VisualScene scene;     // Song mode
    double startSeconds = 0.0;     // where in the song the range starts
    double lengthSeconds = 0.0;

    // Carve's logo after that, in silence (visual/LogoEnding.h): nothing of
    // the song moves for it, and the file is that much longer.
    bool endsWithLogo = false;

    // The frame: 1280x720, or 720x1280 for a short video. The song's shape
    // (scene.size) when the export sets the job up.
    visual::VideoSize size;

    // Draws the frame at `seconds` (song time) in place of the scene when
    // set. Only carve-render --check-video uses it, for a picture whose
    // orientation and colours can be checked in the file.
    std::function<void (juce::Graphics&, juce::Rectangle<float>, double seconds)> paint;
};

// Runs on the calling thread until done. Returns an error, or empty when the
// file is written; a stop asked for through shouldStop leaves no file and
// returns empty too. `progress` goes 0..1.
juce::String encodeVideo (const VideoEncodeJob&, std::atomic<float>& progress, std::function<bool()> shouldStop);

} // namespace carve::app
