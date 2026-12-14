#pragma once

#include <juce_core/juce_core.h>

#include "model/SongModel.h"

namespace carve::test
{

// The song runNativeInstrumentsCheck plays (without the instruments'
// automation when not `automated`).
model::Song buildNativeInstrumentsStressSong (bool automated = true);

// A UTAU voicebank made up for the checks (the repository keeps none): a
// few Japanese CV recordings (か あ さ い ら う) and their oto.ini, the same
// bits every run.
juce::File writeTestVoicebank();

// Carve's built-in effects as carve-core plays them itself
// (carve-core/src/native.rs: their knobs, curves, the song's time and tempo
// and the sidechain all read in Rust) against the way they were played
// before, through this app's host and the kernels' C++ wrappers once a block
// (plugins::setNativeEffects (false)). The two must be the same to the bit.
// Played: the demo, the sample songs, and a song made here to stress what
// moved (every native type, on tracks, a group, a return and the master;
// automated parameters with straight and curved segments, a point alone, a
// value past the range; a compressor keyed by another track; duckers on a
// track, a group and a return following a Kick Designer whose notes fall on
// its loop's seam and on the tempo changes, one after a latent effect with
// its knobs automated; tempo changes), at 44.1 and 96 kHz -- and checks the
// duckers duck there. Prints a line per
// song; returns the number that differ. With `dumpFolder` set, the stress
// song is also saved there (native-effects.carve), for an older
// carve-render to play.
// Run by carve-render --check-native-effects.
int runNativeEffectsCheck (const juce::File& dumpFolder);

// The same for the instruments carve-core plays itself
// (plugins::nativeInstrument: Slate, Drum Synth, Modelled Bass, Piano,
// Electric Bass, Acoustic Drums, Kick Designer, Wavetable, Sampler and drum
// kit, SF2 Player, Break, UTAU, Modelled Voice) against the
// host's kernels (plugins::setNativeInstruments (false)): the demo, the
// sample songs, and a song of every such instrument (a three-beat pattern
// looped over a longer placement, so notes fall on its seam, across it and
// on the tempo changes, a chord; three of each instrument's knobs automated
// as above; a slide, a pitch bend; the Electric Bass's and the Acoustic
// Drums' switches set; another factory kick with a knob of its own moved;
// the Wavetable in unison with a warp, a filter, an LFO synced to the tempo
// on the cutoff and a second oscillator playing an imported table; a
// Sampler's and a drum kit's sounds from WAV, AIFF and FLAC files written
// here, over overlapping key ranges, excerpts, one file missing; two SF2
// players on one font, one on a preset it lacks; three breaks, one
// repitched over cuts of its own, one in even slices, one of a missing
// file, playing with play modes, a tune and a note past the cuts; the
// UTAU singer on a voicebank written here, a lyric on every note; the
// Modelled Voice in Japanese and English, a lyric on every note; latent
// effects after some, automated effects after those), at 44.1 and 96 kHz,
// and that the automation is heard. What
// playback adds (live notes, stops, seeks, loops, a knob turned while it
// plays) is runNativeInstrumentsPlaybackCheck's. With `dumpFolder` set,
// the song is saved there (native-instruments.carve).
// Run by carve-render --check-native-instruments.
int runNativeInstrumentsCheck (const juce::File& dumpFolder);

}
