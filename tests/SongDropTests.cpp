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

TEST_CASE ("A UST is taken with its backing beside it", "[songdrop]")
{
    CHECK (songdrop::kindOf ({ "/a/tune.ust" }) == Kind::ust);
    CHECK (songdrop::kindOf ({ "/a/tune.USTX" }) == Kind::ust);
    CHECK (songdrop::kindOf ({ "/a/pack.zip" }) == Kind::ust);
    CHECK (songdrop::kindOf ({ "/a/off.mp3", "/a/pack.zip" }) == Kind::ust);
    CHECK (songdrop::kindOf ({ "/a/main.ust", "/a/hamo.ust", "/a/off.wav" }) == Kind::ust);
    CHECK (songdrop::kindOf ({ "/a/main.ust", "/a/One.carve" }) == Kind::none);
    CHECK (songdrop::kindOf ({ "/a/off.wav", "/a/off.mp3" }) == Kind::none);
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
