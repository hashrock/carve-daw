// The level axis of a dynamics preview, zoomed and scrolled, and how wide an
// EQ band is drawn. See
// src/app/EffectWindowLayout.h.

#include <cmath>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "app/EffectWindowLayout.h"
#include "kernels/effects/Equaliser.h"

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

TEST_CASE ("An EQ band's edges are where a peak has half its dB", "[effect-window]")
{
    using Kernel = carve::kernels::effects::Equaliser;
    constexpr double rate = 48000.0;

    for (const auto hz : { 60.0f, 1000.0f, 12000.0f })
        for (const auto q : { 0.5f, 1.0f, 4.0f })
            for (const auto gain : { 12.0f, -12.0f })
            {
                std::vector<float> values;
                for (const auto& p : Kernel::parameters)
                    values.push_back (p.defaultValue);
                values[Kernel::midFreq1] = hz;
                values[Kernel::midGain1] = gain;
                values[Kernel::midQ1] = q;

                const auto [low, high] = carve::app::eqBandEdges (hz, q, rate);
                CHECK (low < hz);
                CHECK (high > hz);
                for (const auto edge : { low, high })
                    CHECK (std::abs (Kernel::responseDb (values, rate, (float) edge) - gain * 0.5f) < 0.1f);

                // And back: the Q whose edge is there.
                CHECK (std::abs (carve::app::eqBandQ (hz, high, rate, true, Kernel::maxQ) - q) < 0.001);
                CHECK (std::abs (carve::app::eqBandQ (hz, low, rate, false, Kernel::maxQ) - q) < 0.001);
            }

    // An edge dragged on to the centre, or past it, is the narrowest there is.
    CHECK (carve::app::eqBandQ (1000.0, 1000.0, rate, true, 4.0) == 4.0);
    CHECK (carve::app::eqBandQ (1000.0, 800.0, rate, true, 4.0) == 4.0);
    CHECK (carve::app::eqBandQ (1000.0, 1200.0, rate, false, 4.0) == 4.0);
}
