#pragma once

#include <functional>
#include <optional>

#include <juce_events/juce_events.h>

#include "UpdateFeed.h"

namespace carve::app
{

namespace updates
{
    // Whether this build tells about updates at all. Not one the App Store
    // updates (UpdateFeed.h), nor yet the Android one, which the feed does not know.
   #if CARVE_APP_STORE || JUCE_IOS || JUCE_ANDROID
    inline constexpr bool available = false;
   #else
    inline constexpr bool available = true;
   #endif
}

//==============================================================================
// Reads the update feed (updates::feedUrl) on a thread of its own, so a slow
// or absent network never holds up the app, and hands what it found to
// onDone on the message thread. One read per object.
//
// Nothing goes with the request but what fetching any web page sends; the
// feed is the same file for everyone, so there is nothing to tell it.
class UpdateChecker : private juce::Thread
{
public:
    struct Outcome
    {
        std::optional<updates::Release> release;   // nothing: unreachable, or not a feed this build reads
        bool reached = false;                      // the feed answered at all
    };

    explicit UpdateChecker (std::function<void (Outcome)> onDoneToCall)
        : juce::Thread ("Carve Update Check"), onDone (std::move (onDoneToCall))
    {
        startThread();
    }

    // The read is given up on between its progress callbacks, which come at
    // least once a connection timeout.
    ~UpdateChecker() override
    {
        stopThread (connectTimeoutMs + 2000);
    }

private:
    static constexpr int connectTimeoutMs = 10000;

    void run() override
    {
        Outcome outcome;
        int status = 0;

        const auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                 .withConnectionTimeoutMs (connectTimeoutMs)
                                 .withStatusCode (&status)
                                 .withProgressCallback ([this] (int, int) { return ! threadShouldExit(); });

        if (auto in = juce::URL (updates::feedUrl).createInputStream (options); in != nullptr && status == 200)
        {
            // A feed is a few hundred bytes; more is not one.
            constexpr int maxFeedBytes = 64 * 1024;
            juce::MemoryBlock block;
            in->readIntoMemoryBlock (block, maxFeedBytes);

            outcome.reached = true;
            outcome.release = updates::parseFeed (block.toString());
        }

        if (threadShouldExit())
            return;

        juce::MessageManager::callAsync ([done = onDone, outcome]
        {
            done (outcome);
        });
    }

    const std::function<void (Outcome)> onDone;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UpdateChecker)
};

} // namespace carve::app
