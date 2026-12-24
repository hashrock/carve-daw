#pragma once

#include <algorithm>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "app/GestureTimer.h"

namespace carve::test
{

// Time as the gestures know it (app/GestureTimer.h), which stands still but
// for `pass`: every timer due in that long comes round, in order and on time,
// however busy the machine is. Made before what it times, and gone after it.
struct ManualGestureClock final : app::GestureTimer::Clock
{
    ManualGestureClock()
    {
        jassert (app::GestureTimer::testClock == nullptr);
        app::GestureTimer::testClock = this;
    }

    ~ManualGestureClock() override
    {
        jassert (timers.empty());
        app::GestureTimer::testClock = nullptr;
    }

    static ManualGestureClock& current()
    {
        auto* clock = dynamic_cast<ManualGestureClock*> (app::GestureTimer::testClock);
        REQUIRE (clock != nullptr);
        return *clock;
    }

    void pass (int ms)
    {
        const auto end = time + (juce::uint32) ms;

        for (;;)
        {
            // The first set of those due together.
            const auto next = std::min_element (timers.begin(), timers.end(), [] (const Entry& a, const Entry& b) { return a.due < b.due; });

            if (next == timers.end() || next->due > end)
                break;

            time = next->due;
            next->due += next->period;
            next->timer->timerCallback();   // which may start and stop any of them
        }

        time = end;
    }

    juce::uint32 now() const override  { return time; }

    void start (app::GestureTimer& timer, int ms) override
    {
        stop (timer);
        const auto period = (juce::uint32) std::max (1, ms);
        timers.push_back ({ &timer, time + period, period });
    }

    void stop (app::GestureTimer& timer) override
    {
        std::erase_if (timers, [&timer] (const Entry& e) { return e.timer == &timer; });
    }

    bool isRunning (const app::GestureTimer& timer) const override
    {
        return std::any_of (timers.begin(), timers.end(), [&timer] (const Entry& e) { return e.timer == &timer; });
    }

private:
    struct Entry
    {
        app::GestureTimer* timer;
        juce::uint32 due, period;
    };

    std::vector<Entry> timers;
    juce::uint32 time = 1000;

    JUCE_DECLARE_NON_COPYABLE (ManualGestureClock)
};

} // namespace carve::test
