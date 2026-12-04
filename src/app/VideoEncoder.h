#pragma once

#include <atomic>
#include <functional>

#include <juce_core/juce_core.h>

#include "visual/VisualRenderer.h"

namespace carve::app
{

// The song as a video: the video tracks' pictures, drawn frame by frame
// exactly as the Video window draws them, with a mixdown already rendered to
// a file as the sound. H.264 and AAC in an MP4.
//
// Only where the system has an encoder to hand -- AVFoundation, on the Mac
// and the iPad. Anywhere else canEncodeVideo() is false and the export
// offers no MP4.
bool canEncodeVideo();

struct VideoEncodeJob
{
    juce::File audioFile;          // the mixdown, from the start of the range
    juce::File destination;        // the .mp4, replaced
    visual::VisualScene scene;     // Song mode
    double startSeconds = 0.0;     // where in the song the range starts
    double lengthSeconds = 0.0;
};

// Runs on the calling thread until done. Returns an error, or empty when the
// file is written; a stop asked for through shouldStop leaves no file and
// returns empty too. `progress` goes 0..1.
juce::String encodeVideo (const VideoEncodeJob&, std::atomic<float>& progress, std::function<bool()> shouldStop);

} // namespace carve::app
