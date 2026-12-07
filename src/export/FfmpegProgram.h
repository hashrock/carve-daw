#pragma once

#include <juce_core/juce_core.h>

// The ffmpeg the user has, which writes video (VideoEncoderFfmpeg) and
// compressed audio (AudioEncoderFfmpeg) where the system has no encoder of
// its own. Found once and remembered: $CARVE_FFMPEG if it is set, else the
// first on the PATH, else the usual places a desktop session's PATH may have
// missed.
namespace carve::app::ffmpeg
{

struct Installed
{
    juce::File program;          // juce::File() when there is none
    juce::StringArray encoders;  // what it says it can encode
};

const Installed& getInstalled();

} // namespace carve::app::ffmpeg
