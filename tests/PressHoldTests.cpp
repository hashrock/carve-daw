// A press held still (app/PressHold.h): told by its own events, with no mouse
// down as far as the Desktop knows -- which is how a press by an Apple Pencil,
// or by a finger once a trackpad has been used, looks to the main mouse.

#include <catch2/catch_test_macros.hpp>

#include "app/PressHold.h"

using carve::app::PressHold;

namespace
{
    juce::MouseEvent pressAt (juce::Component& on, juce::Point<float> at, juce::Point<float> down)
    {
        return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &on, &on, {}, down, {}, 1, at != down };
    }

    void wait()
    {
        juce::Thread::sleep (PressHold::holdMs + 100);
        juce::Timer::callPendingTimersSynchronously();
    }

    // Until it is held. JUCE's timer thread counts the time down, and on a busy
    // machine it can be well behind the clock, so a fixed wait is not enough.
    void waitFor (const int& held, int expected)
    {
        for (int i = 0; i < 200 && held < expected; ++i)
        {
            juce::Thread::sleep (50);
            juce::Timer::callPendingTimersSynchronously();
        }
    }
}

TEST_CASE ("A press held still is a hold, whatever the main mouse is doing", "[press-hold]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    juce::Component on;
    PressHold hold;
    int held = 0;
    const juce::Point<float> at { 50.0f, 50.0f };
    REQUIRE_FALSE (juce::Desktop::getInstance().getMainMouseSource().isDragging());

    // With the tremble of a hand.
    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.dragged (pressAt (on, at.translated (4.0f, -3.0f), at));
    waitFor (held, 1);
    CHECK (held == 1);

    // Once only.
    wait();
    CHECK (held == 1);

    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.released (pressAt (on, at, at));
    wait();
    CHECK (held == 1);

    // A drag, even one that comes back.
    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.dragged (pressAt (on, at.translated (30.0f, 0.0f), at));
    hold.dragged (pressAt (on, at, at));
    wait();
    CHECK (held == 1);
}
