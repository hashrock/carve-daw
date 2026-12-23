#pragma once

#include <juce_core/juce_core.h>

namespace carve::app
{

// The engine playing the song: carve-core's playback (MainComponent sets it
// up). Beats into the song, everywhere: seconds are only right for one tempo,
// and the song the engine has is not the app's until it is loaded again after
// an edit (which waits for an export to end).
class OtherTransport
{
public:
    virtual ~OtherTransport() = default;

    virtual bool isPlaying() const = 0;
    virtual void play() = 0;
    virtual void stop() = 0;
    virtual double getPositionBeat() = 0;
    virtual void setPositionBeat (double beat) = 0;
    virtual void setLoop (bool looping, double startBeat, double endBeat) = 0;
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
            engine->setLoop (looping, loopRange.getStart(), loopRange.getEnd());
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

    double getPositionBeat() const
    {
        return engine != nullptr ? engine->getPositionBeat() : position;
    }

    void setPositionBeat (double beat)
    {
        position = beat;
        if (engine != nullptr)
            engine->setPositionBeat (beat);
    }

    bool isLooping() const  { return looping; }

    void setLooping (bool shouldLoop)
    {
        looping = shouldLoop;
        if (engine != nullptr)
            engine->setLoop (looping, loopRange.getStart(), loopRange.getEnd());
    }

    // In beats too.
    juce::Range<double> getLoopRange() const  { return loopRange; }

    void setLoopRange (juce::Range<double> range)
    {
        loopRange = range;
        if (engine != nullptr)
            engine->setLoop (looping, range.getStart(), range.getEnd());
    }

private:
    OtherTransport* engine = nullptr;
    // The loop as the app last set it, which the engine keeps none of to
    // read back, and the position while there is no engine.
    bool looping = false;
    juce::Range<double> loopRange;
    double position = 0.0;
};

} // namespace carve::app
