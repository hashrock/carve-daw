// The audio thread's wake-up for a worker (src/base/RealtimeWake.h): it has
// to behave like the auto-reset juce::WaitableEvent it replaced in the
// Modelled Drums renderer, or a stroke the audio thread asks for waits a
// whole idle timeout before it is rendered.

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "base/RealtimeWake.h"

using carve::RealtimeWake;
using Clock = std::chrono::steady_clock;

TEST_CASE ("A wait with nothing signalled times out", "[realtimewake]")
{
    RealtimeWake wake;
    const auto start = Clock::now();
    CHECK_FALSE (wake.wait (20));
    CHECK (Clock::now() - start >= std::chrono::milliseconds (15));
}

TEST_CASE ("A signal sent before the wait is not lost", "[realtimewake]")
{
    RealtimeWake wake;
    wake.signal();
    const auto start = Clock::now();
    CHECK (wake.wait (5000));
    CHECK (Clock::now() - start < std::chrono::milliseconds (1000));
}

TEST_CASE ("Signals before a wait fold into one, as an auto-reset event's do", "[realtimewake]")
{
    RealtimeWake wake;
    wake.signal();
    wake.signal();
    wake.signal();
    CHECK (wake.wait (5000));
    CHECK_FALSE (wake.wait (20));
}

TEST_CASE ("A signal from another thread wakes the waiter, and what it wrote is visible", "[realtimewake]")
{
    RealtimeWake wake;
    std::atomic<int> handed { 0 };
    int seen = 0;

    std::thread waiter ([&]
    {
        for (int i = 0; i < 100 && seen < 50; ++i)
            if (wake.wait (5000))
                seen = handed.load();
    });

    for (int i = 1; i <= 50; ++i)
    {
        handed.store (i);
        wake.signal();
        std::this_thread::sleep_for (std::chrono::microseconds (200));
    }

    waiter.join();
    CHECK (seen == 50);
}
