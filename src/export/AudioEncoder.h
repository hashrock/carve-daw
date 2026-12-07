#pragma once

#include <functional>
#include <optional>

#include <juce_core/juce_core.h>

namespace carve::app
{

// Compressed audio JUCE has no writer for, written by whatever this machine
// already has -- the same encoders video export uses (see VideoEncoder.h),
// so nothing is added to the build and no patent pool is joined:
//
//   Mac, iPad   AAC through AudioToolbox (AudioEncoderApple.mm). No MP3:
//               the system has a decoder but no encoder.
//   Windows     AAC and MP3 through Media Foundation (AudioEncoderWindows.cpp)
//   Linux       the ffmpeg on the PATH (AudioEncoderFfmpeg.cpp): its aac
//               and libmp3lame
//
// Both are mixdowns from a float WAV the render has already written and
// normalised (see sync::RenderOutput::encode).
enum class AudioCodec { aac, mp3 };

struct AudioCodecFormat
{
    juce::String name;          // for the format menu: "AAC (.m4a)"
    juce::String extension;     // with its dot: ".m4a"
    juce::Array<int> bitrates;  // kbit/s, as the menu offers them, ascending
    int defaultBitrate = 192;   // one of bitrates
    int maxSampleRate = 48000;
};

// What this machine can write, or nothing. Looked for once and remembered.
std::optional<AudioCodecFormat> getAudioCodecFormat (AudioCodec);

// Reads the float WAV and writes the destination, replacing it. Returns an
// error, or empty; a stop asked for through shouldStop (which may be empty)
// leaves no file and returns "cancelled".
juce::String encodeAudio (AudioCodec, const juce::File& floatWav, const juce::File& destination,
                          int bitrateKbps, const std::function<bool()>& shouldStop);

} // namespace carve::app
