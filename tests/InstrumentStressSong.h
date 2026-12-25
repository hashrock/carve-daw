#pragma once

#include <juce_core/juce_core.h>

#include "model/SongModel.h"

namespace carve::test
{

// A song of every instrument carve-core plays itself
// (plugins::nativeInstrument), for the checks that play it: a three-beat
// pattern looped over a longer placement, so notes fall on its seam, across
// it and on the tempo changes, a chord; three of each instrument's knobs
// automated (unless not `automated`); a slide, a pitch bend; the switches the
// trees hold beside the knobs; samples, fonts, breaks, a voicebank and an
// imported wavetable from files written here; and latent and automated
// effects after some.
model::Song buildInstrumentStressSong (bool automated = true);

// A UTAU voicebank made up for the checks (the repository keeps none): a
// few Japanese CV recordings (か あ さ い ら う) and their oto.ini, the same
// bits every run.
juce::File writeTestVoicebank();

}
