// Which files dropped on the main window are taken as a whole song. See
// src/app/SongDrop.h.

#include <catch2/catch_test_macros.hpp>

#include "app/SongDrop.h"

using namespace carve::app;
using songdrop::Kind;

TEST_CASE ("A song or a MIDI file on its own is taken, whatever the case of its extension", "[songdrop]")
{
    CHECK (songdrop::kindOf ({ "/a/Song.carve" }) == Kind::song);
    CHECK (songdrop::kindOf ({ "/a/OLD.ORION" }) == Kind::song);
    CHECK (songdrop::kindOf ({ "/a/tune.mid" }) == Kind::midi);
    CHECK (songdrop::kindOf ({ "/a/tune.MIDI" }) == Kind::midi);
}

TEST_CASE ("Anything else is left to what is under the pointer", "[songdrop]")
{
    CHECK (songdrop::kindOf ({}) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/kick.wav" }) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/Pad.carvepreset" }) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/carve" }) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/One.carve", "/a/Two.carve" }) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/One.carve", "/a/kick.wav" }) == Kind::none);
}
