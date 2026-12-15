// The level axis of a dynamics preview, zoomed and scrolled. See
// src/app/EffectWindowLayout.h.

#include <cmath>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "app/EffectWindowLayout.h"

using carve::app::LevelRange;

TEST_CASE ("Zooming the levels keeps the level under the pointer in its place", "[effect-window]")
{
    LevelRange range;
    const auto placeOf = [&] (float db) { return (db - range.low) / range.span(); };
    const auto before = placeOf (-24.0f);

    range.zoomAround (-24.0f, 0.5f);
    CHECK (std::abs (range.span() - 30.0f) < 0.01f);
    CHECK (std::abs (placeOf (-24.0f) - before) < 0.001f);

    range.zoomAround (-24.0f, 2.0f);
    CHECK (range.isFull());
}

TEST_CASE ("The levels never zoom or scroll past the axis", "[effect-window][property]")
{
    CHECK (rc::check ("any run of zooms and scrolls", []
    {
        LevelRange range;
        const auto moves = *rc::gen::container<std::vector<std::pair<int, int>>> (
            rc::gen::pair (rc::gen::inRange (-900, 300), rc::gen::inRange (-40, 41)));

        for (const auto& [tenthsOfDb, amount] : moves)
        {
            const auto db = (float) tenthsOfDb * 0.1f;
            if (amount % 2 == 0)
                range.zoomAround (db, std::exp2 ((float) amount * 0.1f));
            else
                range.scrollTo (db);

            RC_ASSERT (range.low >= LevelRange::floorDb - 0.01f);
            RC_ASSERT (range.high <= LevelRange::topDb + 0.01f);
            RC_ASSERT (range.span() >= LevelRange::minimumSpanDb - 0.01f);
            RC_ASSERT (range.span() / range.gridStep() <= 6.01f);
        }
    }));
}
