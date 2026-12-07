#include "AudioEncoder.h"

// Where there is no encoder of any kind to hand (see AudioEncoder.h): the
// export offers WAV and Ogg Vorbis only.
namespace carve::app
{

std::optional<AudioCodecFormat> getAudioCodecFormat (AudioCodec)
{
    return std::nullopt;
}

juce::String encodeAudio (AudioCodec, const juce::File&, const juce::File&, int, const std::function<bool()>&)
{
    return "No AAC or MP3 encoder on this system";
}

} // namespace carve::app
