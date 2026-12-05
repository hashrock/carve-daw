// The Generator window's split view: how the height is shared between the
// instrument and the piano roll, and when the instrument scrolls rather than
// being squeezed.

#include <catch2/catch_test_macros.hpp>

#include "app/GeneratorSplitLayout.h"

using namespace carve::app::splitlayout;

namespace
{
constexpr int minTop = 60, minBottom = 240;
}

TEST_CASE ("A split gives the instrument its own height when there is room", "[generator-window]")
{
    CHECK (topHeight (900, 511, minTop, minBottom) == 511);   // 4OSC over a roll of 389
    CHECK (topHeight (900, 349, minTop, minBottom) == 349);
}

TEST_CASE ("A split keeps the roll's minimum before the instrument's wish", "[generator-window]")
{
    // A tall editor on a short screen: the roll keeps its share and the
    // instrument scrolls in what is left.
    CHECK (topHeight (600, 511, minTop, minBottom) == 600 - minBottom);
    // Dragged past either end, the divider stops there.
    CHECK (topHeight (600, 10000, minTop, minBottom) == 600 - minBottom);
    CHECK (topHeight (600, 0, minTop, minBottom) == minTop);
    CHECK (topHeight (600, -50, minTop, minBottom) == minTop);
}

TEST_CASE ("A window too short for both minimums still shows both, the roll first", "[generator-window]")
{
    for (int available : { 1, 40, 100, 200, 299 })
    {
        for (int wanted : { 0, 50, 150, 511, 5000 })
        {
            const auto top = topHeight (available, wanted, minTop, minBottom);
            CAPTURE (available, wanted, top);
            CHECK (top >= 0);
            CHECK (top <= available / 2 + 1);   // never the whole window
            CHECK (available - top >= available / 2);
        }
    }

    // The roll is what gets the room: the instrument keeps its minimum
    // and scrolls.
    CHECK (topHeight (280, 160, minTop, minBottom) == minTop);
    CHECK (topHeight (100, 160, minTop, minBottom) == 50);

    CHECK (topHeight (0, 300, minTop, minBottom) == 0);
    CHECK (topHeight (-7, 300, minTop, minBottom) == 0);
}

TEST_CASE ("The instrument fills its pane until its minimum, then scrolls", "[generator-window]")
{
    constexpr int bar = 8;

    // Nothing it cannot do without: exactly the pane, no scroll bars.
    auto s = scrolledContentSize (900, 300, 0, 0, bar);
    CHECK ((s.width == 900 && s.height == 300));

    // Big enough: still the pane (the editor is centred in it).
    s = scrolledContentSize (900, 500, 686, 349, bar);
    CHECK ((s.width == 900 && s.height == 500));

    // Too short: kept at its height, and the bar down the side takes the
    // width.
    s = scrolledContentSize (900, 200, 686, 349, bar);
    CHECK ((s.width == 900 - bar && s.height == 349));

    // Too narrow: kept at its width, the bar along the bottom takes height.
    s = scrolledContentSize (600, 500, 686, 349, bar);
    CHECK ((s.width == 686 && s.height == 500 - bar));

    // Narrow, and the bottom bar is what makes it too short as well.
    s = scrolledContentSize (600, 352, 686, 349, bar);
    CHECK ((s.width == 686 && s.height == 349));

    // Short, and the side bar is what makes it too narrow as well.
    s = scrolledContentSize (690, 200, 686, 349, bar);
    CHECK ((s.width == 686 && s.height == 349));
}
