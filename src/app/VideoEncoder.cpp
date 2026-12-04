#include "VideoEncoder.h"

// Where there is no AVFoundation (see VideoEncoderApple.mm).
namespace carve::app
{

bool canEncodeVideo()
{
    return false;
}

juce::String encodeVideo (const VideoEncodeJob&, std::atomic<float>&, std::function<bool()>)
{
    return "No video encoder on this system";
}

} // namespace carve::app
