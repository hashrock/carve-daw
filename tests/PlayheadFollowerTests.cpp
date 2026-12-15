// The timeline following the playhead: when it turns the page, and when it
// leaves the view alone. See src/app/PlayheadFollower.h.

#include <optional>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "app/PlayheadFollower.h"

using carve::app::PlayheadFollower;

namespace
{
    // A viewport that goes where the follower says.
    struct Timeline
    {
        PlayheadFollower follower;
        PlayheadFollower::View view { 0, 1000, 10000, 100 };

        bool tick (std::optional<int> playhead, bool active = true, bool held = false)
        {
            const auto x = follower.update (active, playhead, view, held);

            if (x)
                view.x = *x;

            return x.has_value();
        }

        bool shows (int x) const  { return x >= view.x + view.pinnedLeft && x < view.x + view.width; }
    };
}

TEST_CASE ("The page turns when the playhead runs off it, and not before", "[follow]")
{
    Timeline t;
    CHECK_FALSE (t.tick (100));
    CHECK_FALSE (t.tick (999));
    CHECK (t.tick (1000));
    CHECK (t.view.x == 1000 - 100 - 90);   // a tenth of the timeline's 900 before it
    CHECK_FALSE (t.tick (1001));
}

TEST_CASE ("A loop going back to its start is followed back", "[follow]")
{
    Timeline t;
    t.view.x = 5000;
    CHECK_FALSE (t.tick (5500));
    CHECK (t.tick (2000));
    CHECK (t.shows (2000));
}

TEST_CASE ("Starting to play brings the playhead into view", "[follow]")
{
    Timeline t;
    t.view.x = 5000;
    CHECK_FALSE (t.tick (200, false));
    CHECK (t.tick (200));
    CHECK (t.shows (200));
}

TEST_CASE ("Scrolled away by hand, the view stays until the playhead is in it again", "[follow]")
{
    Timeline t;
    t.tick (500);
    t.view.x = 3000;
    CHECK_FALSE (t.tick (510));
    CHECK_FALSE (t.tick (1200));
    CHECK_FALSE (t.tick (3200));   // played into view: followed again
    CHECK (t.tick (4000));

    SECTION ("or playback starts again")
    {
        t.view.x = 8000;
        CHECK_FALSE (t.tick (4010));
        t.tick (4010, false);
        CHECK (t.tick (4010));
    }
}

TEST_CASE ("Nothing moves under a held button; the page turns on letting go", "[follow]")
{
    Timeline t;
    t.tick (900);
    CHECK_FALSE (t.tick (1050, true, true));
    CHECK (t.tick (1060));
}

TEST_CASE ("A playhead outside the pattern leaves the view, and is followed when it comes back", "[follow]")
{
    Timeline t;
    t.tick (900);
    CHECK_FALSE (t.tick (std::nullopt));
    CHECK (t.tick (2000));
}

TEST_CASE ("Followed untouched, the playhead is always on screen", "[follow][property]")
{
    REQUIRE (rc::check ([]
    {
        Timeline t;
        t.view.pinnedLeft = *rc::gen::inRange (0, 200);
        t.view.width = t.view.pinnedLeft + *rc::gen::inRange (1, 2000);
        t.view.contentWidth = t.view.width + *rc::gen::inRange (0, 20000);
        t.view.x = *rc::gen::inRange (0, t.view.contentWidth - t.view.width + 1);

        for (auto x : *rc::gen::container<std::vector<int>> (rc::gen::inRange (t.view.pinnedLeft, t.view.contentWidth)))
        {
            t.tick (x);
            RC_ASSERT (t.shows (x));
            RC_ASSERT (t.view.x >= 0 && t.view.x <= t.view.contentWidth - t.view.width);
        }
    }));
}
