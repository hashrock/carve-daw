#pragma once

#include <juce_core/juce_core.h>

#include "model/SongModel.h"

namespace carve::test
{

// A large song for timing what an edit costs: every instrument carve-core
// plays itself (buildNativeInstrumentsStressSong), each with a chain of
// native effects whose knobs are automated, volume and pan curves, a dense
// pattern placed over a long arrangement, all of it four times over, with
// groups, returns and master effects.
model::Song buildLargeSong();

// How long the app's reload after an edit takes (MainComponent's
// reloadCorePlayback: LiveSync's flush, then CorePlayback::load), split into
// its steps (CorePlayback::LoadTimes), on `song` (a .carve file, or
// buildLargeSong's when none), playing on a device of its own: for moving a
// note, changing a track's volume, moving an automation point and adding a
// track. Prints a table of medians. Run by carve-render --bench-reload.
int runReloadBench (const juce::File& song);

}
