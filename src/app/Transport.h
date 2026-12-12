#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::app
{

// Something other than tracktion playing the song: carve-core's playback
// (Settings > Experimental, or CARVE_CORE_PLAYBACK; MainComponent sets it up). Seconds into the
// song, as tracktion's transport counts them.
class OtherTransport
{
public:
    virtual ~OtherTransport() = default;

    virtual bool isPlaying() const = 0;
    virtual void play() = 0;
    virtual void stop() = 0;
    virtual double getPosition() = 0;
    virtual void setPosition (double seconds) = 0;
    virtual void setLoop (bool looping, double start, double end) = 0;
};

// The transport the app drives -- play, stop, the playhead, the loop --
// whichever engine plays: tracktion's TransportControl, or another once
// `use` has handed one over. What the views ask of a transport, and no more.
class Transport
{
public:
    explicit Transport (te::Edit& editToPlay) : edit (editToPlay) {}

    // Plays through `other` from now on (nullptr: tracktion again), with
    // the loop as the app last set it. Not owned; it must outlive its use
    // here. The position is the caller's to carry over.
    void use (OtherTransport* other)
    {
        alternative = other;
        if (alternative != nullptr)
        {
            alternative->setLoop (looping, loopRange.getStart().inSeconds(), loopRange.getEnd().inSeconds());
        }
        else
        {
            edit.getTransport().looping = looping;
            edit.getTransport().setLoopRange (loopRange);
        }
    }
    bool isTracktion() const  { return alternative == nullptr; }

    bool isPlaying() const
    {
        return alternative != nullptr ? alternative->isPlaying() : edit.getTransport().isPlaying();
    }

    void play()
    {
        if (alternative != nullptr)
            return alternative->play();
        auto& transport = edit.getTransport();
        transport.ensureContextAllocated();
        transport.play (false);
    }

    void stop()
    {
        if (alternative != nullptr)
            return alternative->stop();
        edit.getTransport().stop (false, false);
    }

    te::TimePosition getPosition() const
    {
        return alternative != nullptr ? te::TimePosition::fromSeconds (alternative->getPosition())
                                      : edit.getTransport().getPosition();
    }

    void setPosition (te::TimePosition position)
    {
        if (alternative != nullptr)
            return alternative->setPosition (position.inSeconds());
        edit.getTransport().setPosition (position);
    }

    bool isLooping() const
    {
        return alternative != nullptr ? looping : edit.getTransport().looping.get();
    }

    void setLooping (bool shouldLoop)
    {
        looping = shouldLoop;
        if (alternative != nullptr)
            return alternative->setLoop (looping, loopRange.getStart().inSeconds(), loopRange.getEnd().inSeconds());
        edit.getTransport().looping = shouldLoop;
    }

    te::TimeRange getLoopRange() const
    {
        return alternative != nullptr ? loopRange : edit.getTransport().getLoopRange();
    }

    void setLoopRange (te::TimeRange range)
    {
        loopRange = range;
        if (alternative != nullptr)
            return alternative->setLoop (looping, range.getStart().inSeconds(), range.getEnd().inSeconds());
        edit.getTransport().setLoopRange (range);
    }

    // tracktion's playback graph, which another engine plays without.
    void ensureContextAllocated()
    {
        if (alternative == nullptr)
            edit.getTransport().ensureContextAllocated();
    }

private:
    te::Edit& edit;
    OtherTransport* alternative = nullptr;
    // The loop as the app last set it, for an engine that keeps none itself
    // to read back.
    bool looping = false;
    te::TimeRange loopRange;
};

} // namespace carve::app
