#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// Whether re-rendering a song from its tracks' dry signals (what each
// instrument made, before the effects: CoreAnalysis::Dry) gives what a full
// render gives, with real effects, and how much sooner. The song is analysed
// in full keeping its dry signals, then from them: the same samples, every
// stem and the mix. Then one effect's knob is turned and the song analysed
// from the dry signals and in full again: the same samples again, and not
// the first ones. Prints the times; returns the number of failed checks.
// Only in a build with carve-core. Run by carve-render --check-dry-replay.
int runDryReplayCheck (tracktion::Engine&, const juce::File& song);

}
