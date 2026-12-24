#pragma once

#include <memory>

#include <catch2/catch_test_macros.hpp>

#include <juce_events/juce_events.h>

namespace carve::test
{

// Every message posted so far, delivered. By a message of its own, which comes
// after them all: running the loop for so many milliseconds delivers as many
// as the machine has time for. Says nothing of timers.
inline void deliverMessages()
{
    const auto arrived = std::make_shared<bool> (false);
    REQUIRE (juce::MessageManager::callAsync ([arrived] { *arrived = true; }));

    for (int i = 0; i < 2000 && ! *arrived; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    REQUIRE (*arrived);
}

} // namespace carve::test
