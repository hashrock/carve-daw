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
    double getPositionBeat() override            { return playback.getPositionBeat(); }
    void setPositionBeat (double beat) override  { playback.setPositionBeat (beat); }
    void setLoop (bool looping, double start, double end) override  { playback.setLoop (looping && end > start, start, end); }
    sync::CorePlayback& playback;
};

} // namespace carve::test
