#pragma once

#include <functional>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// The first finger's press, kept back for a moment.
//
// Two fingers never land together: one is down some hundredths of a second
// before the other. An editor that acts on the first at once draws a note,
// and plays it, on the way into every scroll and pinch. So a finger's press,
// and what it does next, is held here until it is clear that it is alone --
// it has lifted, or waitMs has gone by -- and is then played back in order.
// If a second finger comes first, it is dropped: the editor never knew.
//
// Only for fingers. A mouse has no second one to wait for, and neither does
// a pencil, whose line should start under its tip.
class FirstFingerWait : private juce::Timer
{
public:
    // Long enough for the second finger of a hand put down without care,
    // short enough that a note held down still seems to come at once. A tap
    // is over sooner, and is acted on as it lifts.
    static constexpr int waitMs = 80;

    enum class Step { press, move, lift };

    std::function<void (Step, const juce::MouseEvent&)> play;

    bool isHolding() const  { return ! steps.empty(); }

    void hold (const juce::MouseEvent& press)
    {
        steps.clear();
        steps.emplace_back (Step::press, press);
        heldAt = juce::Time::getMillisecondCounter();
        startTimer (waitMs);
    }

    void add (Step step, const juce::MouseEvent& e)  { steps.emplace_back (step, e); }

    // It is alone: everything it did, now.
    void release()
    {
        stopTimer();

        for (const auto& [step, e] : std::exchange (steps, {}))
            if (play)
                play (step, e);
    }

    // It was the first of two.
    void drop()
    {
        stopTimer();
        steps.clear();
    }

private:
    // JUCE's timers count the time their thread had been asleep against one
    // started since, so after a quiet spell this comes early -- at once, even.
    void timerCallback() override
    {
        const auto left = waitMs - (int) (juce::Time::getMillisecondCounter() - heldAt);

        if (left > 0)
            startTimer (left);
        else
            release();
    }

    std::vector<std::pair<Step, juce::MouseEvent>> steps;
    juce::uint32 heldAt = 0;
};

} // namespace carve::app
