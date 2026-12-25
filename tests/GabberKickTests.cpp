// The Kick Designer's drive stages kept as JSON in the song
// (src/plugins/GabberKickDsp). How a patch sounds is carve-core's
// (carve-core/src/instruments/gabber_kick) and tested there.

#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include "plugins/GabberKickDsp.h"

using namespace carve::plugins::gabber;

TEST_CASE ("stages survive being stored as JSON", "[gabber]")
{
    const auto stages = getFactoryPreset (1).stages;
    const auto read = stagesFromJson (stagesToJson (stages));

    REQUIRE (read.size() == stages.size());

    for (size_t i = 0; i < stages.size(); ++i)
    {
        CHECK (read[i].shape == stages[i].shape);
        CHECK (read[i].mix == stages[i].mix);
        REQUIRE (read[i].points.size() == stages[i].points.size());
        CHECK (std::abs (read[i].points[3].y - stages[i].points[3].y) < 1.0e-9);
    }
}

TEST_CASE ("malformed stage JSON reads as nothing, and missing fields as defaults", "[gabber]")
{
    CHECK (stagesFromJson ("not json").empty());
    CHECK (stagesFromJson ("[1, 2]").empty());

    const auto read = stagesFromJson (R"([{"drive": 3, "shape": "Wavefold"}])");

    REQUIRE (read.size() == 1);
    CHECK (read[0].drive == 3.0);
    CHECK (read[0].shape == Shape::wavefold);
    CHECK (read[0].points == getShapePoints (Shape::wavefold));
    CHECK (read[0].q == 1.0);
}
