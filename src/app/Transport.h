#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::app
{

// The engine playing the song: carve-core's playback (MainComponent sets it
// up). Seconds into the song.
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

// The transport the app drives -- play, stop, the playhead, the loop -- over
// the engine `use` has handed over. Without one (the audio device did not
// open, or a view shown on its own) it plays nothing and keeps the position
// and the loop for when there is. What the views ask of a transport, and no
// more.
class Transport
{
public:
    Transport() = default;

    // Plays through `other` from now on (nullptr: nothing), with the loop as
    // the app last set it. Not owned; it must outlive its use here. The
    // position is the caller's to carry over.
    void use (OtherTransport* other)
    {
        engine = other;
        if (engine != nullptr)
            engine->setLoop (looping, loopRange.getStart().inSeconds(), loopRange.getEnd().inSeconds());
    }

    bool isPlaying() const  { return engine != nullptr && engine->isPlaying(); }

    void play()
    {
        if (engine != nullptr)
            engine->play();
    }

    void stop()
    {
        if (engine != nullptr)
            engine->stop();
    }

    te::TimePosition getPosition() const
    {
        return engine != nullptr ? te::TimePosition::fromSeconds (engine->getPosition()) : position;
    }

    void setPosition (te::TimePosition newPosition)
    {
        position = newPosition;
        if (engine != nullptr)
            engine->setPosition (newPosition.inSeconds());
    }

    bool isLooping() const  { return looping; }

    void setLooping (bool shouldLoop)
    {
        looping = shouldLoop;
        if (engine != nullptr)
            engine->setLoop (looping, loopRange.getStart().inSeconds(), loopRange.getEnd().inSeconds());
    }

    te::TimeRange getLoopRange() const  { return loopRange; }

    void setLoopRange (te::TimeRange range)
    {
        loopRange = range;
        if (engine != nullptr)
            engine->setLoop (looping, range.getStart().inSeconds(), range.getEnd().inSeconds());
    }

private:
    OtherTransport* engine = nullptr;
    // The loop as the app last set it, which the engine keeps none of to
    // read back, and the position while there is no engine.
    bool looping = false;
    te::TimeRange loopRange;
    te::TimePosition position;
};

} // namespace carve::app
