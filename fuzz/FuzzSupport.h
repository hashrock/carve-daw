#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <carve_singing.h>
#include <juce_core/juce_core.h>

// What every fuzz target in fuzz/targets shares. Each target is one
// LLVMFuzzerTestOneInput, built twice (fuzz/CMakeLists.txt): against
// libFuzzer, which calls it with inputs it makes up, and against
// ReplayMain.cpp, which calls it with the files of a corpus -- so what the
// fuzzer once found keeps being run, by any compiler, as a regression test.

// A property the target holds the code to beyond "does not crash": a load
// that comes out different when saved and loaded again, an import that
// leaves a note outside the model's ranges. Not assert(): the fuzz build is
// NDEBUG (JUCE's jassert only logs anyway), and this has to stop the run
// whatever the build, so libFuzzer keeps the input that broke it.
#define CARVE_FUZZ_CHECK(condition)                                                     \
    do                                                                                  \
    {                                                                                   \
        if (! (condition))                                                              \
        {                                                                               \
            std::fprintf (stderr, "CARVE_FUZZ_CHECK failed: %s (%s:%d)\n", #condition,  \
                          __FILE__, __LINE__);                                          \
            std::abort();                                                               \
        }                                                                               \
    } while (false)

// libFuzzer's entry point, which every target defines and ReplayMain calls.
extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size);

namespace carve::fuzz
{

// carve-core's C interface catches a panic and answers as for nothing, which
// would hide the bug from the fuzzer: here it stops the run, as a crash does.
inline const bool panicsStopTheRun = (carve_abort_on_panic(), true);

inline juce::String utf8 (const std::uint8_t* data, size_t size)
{
    return juce::String::fromUTF8 (reinterpret_cast<const char*> (data), (int) size);
}

} // namespace carve::fuzz
