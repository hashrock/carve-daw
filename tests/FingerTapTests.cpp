// Two fingers tapped on the Flipbook editor's canvas undo, three redo: what
// counts as a tap, as against a stroke, a pinch or a hold. See
// src/app/FingerTaps.h.

#include <catch2/catch_test_macros.hpp>

#include "app/FingerTaps.h"

using carve::app::gestures::FingerTaps;

TEST_CASE ("Two fingers down and up together are a tap", "[fingertaps]")
{
    FingerTaps taps;
    taps.fingerDown (0, 1000, 100, 100);
    taps.fingerDown (1, 1030, 200, 100);
    taps.fingerMoved (0, 103, 98);
    CHECK (taps.fingerUp (1, 1120) == 0);       // one is still down
    CHECK (taps.fingerUp (0, 1150) == 2);
    CHECK (taps.isEmpty());
}

TEST_CASE ("Three fingers are a tap of three", "[fingertaps]")
{
    FingerTaps taps;
    taps.fingerDown (0, 0, 100, 100);
    taps.fingerDown (1, 20, 200, 100);
    taps.fingerDown (2, 40, 300, 100);
    CHECK (taps.fingerUp (0, 150) == 0);
    CHECK (taps.fingerUp (2, 160) == 0);
    CHECK (taps.fingerUp (1, 170) == 3);
}

TEST_CASE ("One finger is never a tap: it draws", "[fingertaps]")
{
    FingerTaps taps;
    taps.fingerDown (0, 0, 100, 100);
    CHECK (taps.fingerUp (0, 50) == 0);

    SECTION ("nor two in turn, the first up before the second is down")
    {
        taps.fingerDown (1, 80, 200, 100);
        CHECK (taps.fingerUp (1, 130) == 0);
    }
}

TEST_CASE ("Fingers held too long are not a tap", "[fingertaps]")
{
    FingerTaps taps;
    taps.fingerDown (0, 0, 100, 100);
    taps.fingerDown (1, 10, 200, 100);
    taps.fingerUp (0, FingerTaps::maxMilliseconds);
    CHECK (taps.fingerUp (1, FingerTaps::maxMilliseconds + 1) == 0);
}

TEST_CASE ("Fingers that moved -- a pinch, a pan, a stroke -- are not a tap", "[fingertaps]")
{
    FingerTaps taps;
    taps.fingerDown (0, 0, 100, 100);
    taps.fingerDown (1, 10, 200, 100);

    SECTION ("spread apart")
    {
        taps.fingerMoved (1, 200 + FingerTaps::maxMovement + 1, 100);
        taps.fingerMoved (1, 200, 100);     // and back: it still moved
        taps.fingerUp (0, 100);
        CHECK (taps.fingerUp (1, 110) == 0);
    }

    SECTION ("the first drew a line before the second came down")
    {
        FingerTaps drawn;
        drawn.fingerDown (0, 0, 100, 100);
        drawn.fingerMoved (0, 140, 100);
        drawn.fingerDown (1, 60, 200, 100);
        drawn.fingerUp (0, 100);
        CHECK (drawn.fingerUp (1, 110) == 0);
    }
}

TEST_CASE ("Each tap is judged on its own", "[fingertaps]")
{
    FingerTaps taps;

    // A pinch first...
    taps.fingerDown (0, 0, 100, 100);
    taps.fingerDown (1, 10, 200, 100);
    taps.fingerMoved (1, 300, 100);
    taps.fingerUp (0, 900);
    CHECK (taps.fingerUp (1, 910) == 0);

    // ...then a tap, which it does not spoil.
    taps.fingerDown (3, 2000, 100, 100);
    taps.fingerDown (4, 2010, 200, 100);
    taps.fingerUp (3, 2100);
    CHECK (taps.fingerUp (4, 2110) == 2);

    // A finger it never saw come down changes nothing.
    CHECK (taps.fingerUp (7, 2200) == 0);
}
