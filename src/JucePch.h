#pragma once

// What carve-core and the apps precompile (CARVE_USE_PCH in CMakeLists.txt):
// the JUCE modules nearly every source of theirs includes. Parsing them was
// most of the compile time of a source that includes one of them
// (docs/build-time-profile.md). Nothing includes this file: the build puts
// it ahead of every source, which is why a forgotten #include still
// compiles on the Mac and is found by the builds without the PCH.

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_gui_extra/juce_gui_extra.h>
