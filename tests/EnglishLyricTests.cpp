#include <catch2/catch_test_macros.hpp>

#include "voice/EnglishLyric.h"

using namespace carve::voice;

// How a word is read and shared out over its notes is tested where it is done,
// in carve-core/src/singing/english.rs.
TEST_CASE ("English: extenders carry a word on or hold its vowel", "[english]")
{
    CHECK (english::isExtender ("+"));
    CHECK (english::isExtender (" +~ "));
    CHECK (english::isExtender ("+*"));
    CHECK (! english::isExtender ("++"));
    CHECK (! english::isExtender ("a+"));
}
