#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace carve::sync
{

// The song's tempo map, made from the model alone: the very sequence that
// EditSync's tempo sync (syncTempoSequence) leaves in an Edit, so a beat
// turns into the same second through either. What compiles clip content
// (ClipContent.h) and the song carve-core plays (CoreSong.h) convert with
// this, so neither needs an Edit for it.
//
// It is tracktion_core's tempo::Sequence, a value with no Edit or engine
// behind it, and so it repeats tracktion's arithmetic to the last bit.
tracktion::tempo::Sequence tempoSequenceOf (const model::Song&);

// Where the song ends, in seconds: the end of its last placement
// (Song::getLengthBeats) by its tempo map. What "the whole song" renders.
double songLengthSeconds (const model::Song&);

} // namespace carve::sync
