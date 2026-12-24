#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <utility>

#include "GestureTimer.h"

namespace carve::app
{

// A press held still, timed by a component that does something of its own
// with one (the rest of the app has LongPressAsRightClick, LongPress.h).
//
// It goes by the events of the press itself. Asking the Desktop for its main
// mouse does not do: on an iPad an Apple Pencil is another source than a
// finger, and once a trackpad has been used the main one is the trackpad, so
// the press being held never looked held.
class PressHold : private GestureTimer
{
public:
    static constexpr int holdMs = 500;
    static constexpr int slopPixels = 10;   // a finger is never perfectly still

    // Whether a press has gone far enough to be a drag.
    static bool hasMoved (const juce::MouseEvent& e)  { return e.getDistanceFromDragStart() > slopPixels; }

    void begin (const juce::MouseEvent& e, std::function<void()> whenHeld)
    {
        type = e.source.getType();
        index = e.source.getIndex();
        action = std::move (whenHeld);
        startTimer (holdMs);
    }

    void dragged (const juce::MouseEvent& e)
    {
        if (isOurs (e) && hasMoved (e))
            cancel();
    }

    void released (const juce::MouseEvent& e)
    {
        if (isOurs (e))
            cancel();
    }

    void cancel()  { stopTimer(); }

private:
    bool isOurs (const juce::MouseEvent& e) const
    {
        return e.source.getType() == type && e.source.getIndex() == index;
    }

    void timerCallback() override
    {
        stopTimer();

        // Moved out first: what it does may start another.
        if (const auto held = std::exchange (action, nullptr))
            held();
    }

    juce::MouseInputSource::InputSourceType type = juce::MouseInputSource::InputSourceType::mouse;
    int index = 0;
    std::function<void()> action;
};

} // namespace carve::app
