// A press held still (app/PressHold.h): told by its own events, with no mouse
// down as far as the Desktop knows -- which is how a press by an Apple Pencil,
// or by a finger once a trackpad has been used, looks to the main mouse.

#include <catch2/catch_test_macros.hpp>

#include "ManualGestureClock.h"
#include "app/PressHold.h"

using carve::app::PressHold;

namespace
{
    juce::MouseEvent pressAt (juce::Component& on, juce::Point<float> at, juce::Point<float> down)
    {
        return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &on, &on, {}, down, {}, 1, at != down };
    }
}

TEST_CASE ("A press held still is a hold, whatever the main mouse is doing", "[press-hold]")
{
    const juce::ScopedJuceInitialiser_GUI gui;
    carve::test::ManualGestureClock clock;
    juce::Component on;
    PressHold hold;
    int held = 0;
    const juce::Point<float> at { 50.0f, 50.0f };
    REQUIRE_FALSE (juce::Desktop::getInstance().getMainMouseSource().isDragging());

    // With the tremble of a hand.
    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.dragged (pressAt (on, at.translated (4.0f, -3.0f), at));
    clock.pass (PressHold::holdMs - 1);
    CHECK (held == 0);
    clock.pass (1);
    CHECK (held == 1);

    // Once only.
    clock.pass (PressHold::holdMs * 2);
    CHECK (held == 1);

    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.released (pressAt (on, at, at));
    clock.pass (PressHold::holdMs * 2);
    CHECK (held == 1);

    // A drag, even one that comes back.
    hold.begin (pressAt (on, at, at), [&] { ++held; });
    hold.dragged (pressAt (on, at.translated (30.0f, 0.0f), at));
    hold.dragged (pressAt (on, at, at));
    clock.pass (PressHold::holdMs * 2);
    CHECK (held == 1);
}
