// What the length panel's presses make of a pattern's length
// (src/app/PatternLengthPanel.h).

#include <catch2/catch_test_macros.hpp>

#include "app/PatternLengthPanel.h"

using Panel = carve::app::PatternLengthPanel;
using Step = Panel::Step;

TEST_CASE ("A pattern's length goes by whole bars, and never under one", "[pattern-length]")
{
    CHECK (Panel::stepped (4.0, Step::less) == 3.0);
    CHECK (Panel::stepped (4.0, Step::more) == 5.0);
    CHECK (Panel::stepped (4.0, Step::half) == 2.0);
    CHECK (Panel::stepped (4.0, Step::twice) == 8.0);

    CHECK (Panel::stepped (1.0, Step::less) == 1.0);
    CHECK (Panel::stepped (1.0, Step::half) == 1.0);
    CHECK (Panel::stepped (5.0, Step::half) == 3.0);   // the odd bar is kept

    // Between two bars: to the next one that way.
    CHECK (Panel::stepped (2.5, Step::less) == 2.0);
    CHECK (Panel::stepped (2.5, Step::more) == 3.0);
    CHECK (Panel::stepped (0.5, Step::less) == 1.0);

    // A whole number of bars that division left a hair off.
    CHECK (Panel::stepped (3.0000000001, Step::less) == 2.0);
    CHECK (Panel::stepped (2.9999999999, Step::more) == 4.0);
}

TEST_CASE ("The limit stops a pattern growing but does not cut one already past it", "[pattern-length]")
{
    const auto limit = carve::app::maxEditableBars;
    CHECK (Panel::stepped (limit, Step::more) == limit);
    CHECK (Panel::stepped (limit - 1.0, Step::twice) == limit);
    CHECK (Panel::stepped (limit + 10.0, Step::more) == limit + 10.0);
    CHECK (Panel::stepped (limit + 10.0, Step::less) == limit + 9.0);
}
