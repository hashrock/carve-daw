#pragma once

#include <string>

#include "voice/VocalScore.h"

// A few words of the CMU Pronouncing Dictionary, in the form
// tools/build-en-dict.mjs writes it (the app compiles in the whole). The
// dictionary is set once a process, so every suite that reads English hands
// in this one.
namespace carve::tests
{
inline void useTestDictionary()
{
    static const std::string text = "ball b ao1 l\n"
                                    "friends f r eh1 n d z\n"
                                    "game g ey1 m\n"
                                    "hello hh ah0 l ow1\n"
                                    "little l ih1 t ah0 l\n"
                                    "my m ay1\n"
                                    "star s t aa1 r\n"
                                    "twinkle t w ih1 ng k ah0 l\n";
    carve::voice::vocal::setEnglishDictionary (text.data(), text.size());
}
} // namespace carve::tests
