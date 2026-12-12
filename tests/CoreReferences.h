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
// CARVE_WRITE_CORE_REFERENCES=1 made the file, from a build that still had
// tracktion's renderer; nothing can write it now. A scenario changed on
// purpose has its entry removed (it is then reported as having none) or
// written again from carve-core's own render with CARVE_WRITE_CORE_REFERENCES=core.
namespace carve::test::references
{

// Which renders a run records instead of comparing: tracktion's (=1, while
// it still rendered), carve-core's own (=core), or none.
bool writingFromTracktion();
bool writingFromCore();

// Records tracktion's render of `key`, when writingFromTracktion.
void record (const juce::String& key, const juce::AudioBuffer<float>& byTracktion);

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
