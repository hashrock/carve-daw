#pragma once

#include "SignalPathChecks.h"

namespace carve::test
{

// Plays every factory preset of every built-in instrument through a phrase
// that suits it (a groove for the kits, a line for the basses, chords and a
// tune for the keys, a sung line for the voice), renders each one to its own
// WAV in `folder`, and prints a table of what came out:
//
//   peak       dBFS of the loudest sample (0.0 means it clipped)
//   RMS        dBFS over the loudest 400 ms
//   low        how much of that is below 200 Hz, in dB against the whole
//              (how "thick" the sound is, the complaint the presets answer)
//   CPU        render time against the audio's length, single-threaded
//
// and the same in folder/presets.md (a table), folder/presets.json (for
// scripts, and for the next run's --compare) and folder/index.html (the
// table with a player on every row). Also checks that a preset, once
// applied, is recognised as itself (the preset bar's tick).
//
// `filter`, when not empty, is a substring of the instrument or preset name.
// Returns the number of presets that were silent, clipped, or not recognised.
// Run by carve-render --audition-presets.
struct AuditionOptions
{
    juce::String filter;

    // An earlier run's folder. Each preset is then reported as the same
    // (its WAV byte for byte), changed (with how far the two WAVs part, and
    // what moved in the measurements), new, or gone; index.html plays the
    // earlier one beside the new.
    juce::File compareWith;

    // Plugin states to audition in place of the factory presets: a
    // <PLUGIN type="..."> element saved from a song, a preset file or the
    // Wavetable host. Played with the phrase their instrument gets, and
    // named after the file.
    juce::Array<juce::File> states;
};

int runPresetAudition (RenderSong render, const juce::File& folder, const AuditionOptions&);

// Slate's level against tracktion's 4OSC, which it took over from in 0.35:
// the default patch, every factory preset and old songs' 4OSC patches, each
// played as --audition-presets plays it, must come out within 0.5 dB of what
// v0.34 played them at (kept in PresetAudition.cpp, with how they were
// measured). Returns the number of cases that do not.
// Run by carve-render --check-slate-level.
int runSlateLevelCheck (RenderSong render);

}
