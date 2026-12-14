#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// Carve's built-in effects as carve-core plays them itself
// (carve-core/src/native.rs: their knobs, curves, the song's time and tempo
// and the sidechain all read in Rust) against the way they were played
// before, through this app's host and the kernels' C++ wrappers once a block
// (plugins::setNativeEffects (false)). The two must be the same to the bit.
// Played: the demo, the sample songs, and a song made here to stress what
// moved (every native type, on tracks, a group, a return and the master;
// automated parameters with straight and curved segments, a point alone, a
// value past the range; a compressor keyed by another track; latency before
// automated effects and before a ducker, which stays hosted; tempo changes),
// at 44.1 and 96 kHz. Prints a line per
// song; returns the number that differ. With `dumpFolder` set, the stress
// song is also saved there (native-effects.carve), for an older
// carve-render to play.
// Run by carve-render --check-native-effects.
int runNativeEffectsCheck (const juce::File& dumpFolder);

}
