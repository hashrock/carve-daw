#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// How much memory a UTAU singer holds for a part: a part of `numPhrases`
// twelve-note phrases is sung through EditSync with a real voicebank, and the
// process's resident size is read before and after, next to what the singer
// says it holds -- the synthesised notes, and the WORLD analyses kept for
// re-use. For judging what a phone can afford.
// Run by carve-render --bench-utau-memory <voicebank folder> [phrases] [beats a note].
int runUtauMemoryBench (tracktion::Engine&, const juce::File& voicebankFolder, int numPhrases, double beatsPerNote);

}
