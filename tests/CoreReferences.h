#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

// What tracktion rendered, kept for after it is gone (M3 stage 3 item 13).
// The carve-core checks (--check-core-export, --check-core-playback) used to
// render each scenario with tracktion too and compare sample by sample.
// tracktion's last renders of the built-in scenarios (the sample songs and
// the checks' own songs) are kept in tests/references/core-references.json
// as loudness envelopes: per channel, the RMS of every 4800-sample window in
// hundredths of a dB, with the length and the peak. carve-core's renders are
// compared against them. What that no longer catches: a difference below
// about 0.1 dB in a window's loudness (a phase, a sample's shift inside a
// window, a change 60 dB under the music).
//
// CARVE_WRITE_CORE_REFERENCES=1 made the file, from the last build that had
// tracktion's renderer (4ed7386); nothing can write tracktion's renders
// again. A scenario changed on purpose is written again from carve-core's
// own render with CARVE_WRITE_CORE_REFERENCES=core: from then on it guards
// against change, not against tracktion. The sample songs have entries from
// both checks (their exports, and "playback / <song>"), so a change to how
// they sound is written again by running both.
//
// They were rendered on a Mac. A scenario that sounds a little different on
// Linux and Windows (Back Room's drums: the OS's libm) has an entry of its
// own in tests/references/core-references-other-os.json, read there in
// place of the shared one and rewritten there by
// CARVE_WRITE_CORE_REFERENCES=core. A change to such a scenario's sound is
// written again on a Mac and on Linux.
namespace carve::test::references
{

// Whether this run records carve-core's renders instead of comparing them
// (CARVE_WRITE_CORE_REFERENCES=core).
bool writingFromCore();

// The verdict on one render against its kept envelope.
struct Verdict
{
    bool found = false;   // no entry: nothing to compare (a song file of the user's)
    bool ok = false;
    juce::String text;    // for the check's line
};

// `key` names the scenario ("<song> / <what>"); `audio` is stereo. Compares,
// or records when writing (then always ok).
Verdict compare (const juce::String& key, const juce::AudioBuffer<float>& audio);

// Writes what this run recorded, if it recorded anything. At the end of a run.
void save();

} // namespace carve::test::references
