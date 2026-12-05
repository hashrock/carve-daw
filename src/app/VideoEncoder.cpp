#include "VideoEncoder.h"

// Where there is no encoder of any kind to hand (see VideoEncoder.h): the
// export does not offer video at all.
namespace carve::app
{

std::optional<VideoFormat> getVideoFormat()
{
    return std::nullopt;
}

juce::String getVideoUnavailableReason()
{
    return {};
}

juce::String encodeVideo (const VideoEncodeJob&, std::atomic<float>&, std::function<bool()>)
{
    return "No video encoder on this system";
}

} // namespace carve::app
