#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The timer the gestures are told apart by -- how long a finger is waited for,
// how long a press is a long one -- and the clock it goes by: JUCE's own of
// each, unless a test has put a clock of its own in their place.
//
// How long the message loop has run says nothing of whether a timer has come
// round: on a busy machine JUCE's can be far behind. A test that waited for
// one in real time would be about the machine it ran on.
class GestureTimer
{
public:
    // What a test turns by hand (tests/ManualGestureClock.h). Set before any
    // timer is started, and outlives them all.
    struct Clock
    {
        virtual ~Clock() = default;
        virtual juce::uint32 now() const = 0;
        virtual void start (GestureTimer&, int ms) = 0;
        virtual void stop (GestureTimer&) = 0;
        virtual bool isRunning (const GestureTimer&) const = 0;
    };

    static inline Clock* testClock = nullptr;

    GestureTimer() = default;

    virtual ~GestureTimer()
    {
        if (testClock != nullptr)
            testClock->stop (*this);
    }

    // When an event was, by the same clock.
    static juce::int64 timeOf (const juce::MouseEvent& e)
    {
        return testClock != nullptr ? (juce::int64) testClock->now() : e.eventTime.toMilliseconds();
    }

    // Again and again, until stopped.
    virtual void timerCallback() = 0;

protected:
    static juce::uint32 now()
    {
        return testClock != nullptr ? testClock->now() : juce::Time::getMillisecondCounter();
    }

    void startTimer (int ms)
    {
        if (testClock != nullptr)
            testClock->start (*this, ms);
        else
            timer.startTimer (ms);
    }

    void stopTimer()
    {
        if (testClock != nullptr)
            testClock->stop (*this);
        else
            timer.stopTimer();
    }

    bool isTimerRunning() const
    {
        return testClock != nullptr ? testClock->isRunning (*this) : timer.isTimerRunning();
    }

private:
    struct Timer : juce::Timer
    {
        explicit Timer (GestureTimer& g) : gesture (g) {}
        void timerCallback() override  { gesture.timerCallback(); }
        GestureTimer& gesture;
    };

    Timer timer { *this };

    JUCE_DECLARE_NON_COPYABLE (GestureTimer)
};

} // namespace carve::app
