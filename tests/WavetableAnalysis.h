#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// How each factory wavetable changes along its Position, measured and made
// audible, for judging by ear which tables move in an interesting way and
// which need work. For every table, into `folder`:
//
//   NN-name-sweep.wav     C3 held for eight seconds while Position goes 0 -> 1
//   NN-name-velocity.wav  C3 struck eight times, velocity 16 -> 127, with
//                         velocity driving Position (and, at the default
//                         sensitivity, the level) the way a preset would
//
// and report.html: per table, curves of brightness (spectral centroid, in
// octaves over the fundamental), loudness (A-weighted) and the step-by-step
// change of the spectrum along Position, the WAVs as players beside them,
// and a few flags for a first listen (little change, uneven steps, loudness
// swings, crossfade dips between frames).
//
// The measures are taken from the frames the oscillator actually reads at C3
// (48 kHz), crossfaded at 65 positions, so they are exact rather than
// estimated from a rendering. Run by carve-render --analyse-wavetables.
// Returns 0, or 1 when the folder cannot be written.
int runWavetableAnalysis (const juce::File& folder);

}
