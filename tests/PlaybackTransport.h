#pragma once

#include "app/Transport.h"
#include "sync/CoreRender.h"

namespace carve::test
{

// carve-core's playback as the app's Transport drives it: what MainComponent's
// CoreTransport is.
struct PlaybackTransport final : app::OtherTransport
{
    explicit PlaybackTransport (sync::CorePlayback& p) : playback (p) {}
    bool isPlaying() const override              { return playback.isPlaying(); }
    void play() override                         { playback.play(); }
    void stop() override                         { playback.stop(); }
    double getPosition() override                { return playback.getPosition(); }
    void setPosition (double seconds) override   { playback.setPosition (seconds); }
    void setLoop (bool looping, double start, double end) override  { playback.setLoop (looping && end > start, start, end); }
    sync::CorePlayback& playback;
};

} // namespace carve::test
