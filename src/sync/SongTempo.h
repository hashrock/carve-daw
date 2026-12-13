#pragma once

#include "TempoSequence.h"
#include "model/SongModel.h"

namespace carve::sync
{

// The song's tempo map, made from the model alone. What compiles clip
// content (ClipContent.h), the song carve-core plays (CoreSong.h) and the
// hosted plugins' play head convert with, so a beat turns into the same
// second everywhere.
TempoSequence tempoSequenceOf (const model::Song&);

// Where the song ends, in seconds: the end of its last placement
// (Song::getLengthBeats) by its tempo map. What "the whole song" renders.
double songLengthSeconds (const model::Song&);

} // namespace carve::sync
