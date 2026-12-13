#pragma once

#include <functional>

#include "model/SongModel.h"
#include "plugins/SamplerPlugin.h"

// What the sync does to a song's plugins with the song alone: no Edit, no
// tracktion object.
namespace carve::sync
{

// Reads each external plugin's state (its getStateInformation blob) back into
// the song: the one setting a plugin keeps outside the song, since a plugin's
// own window changes it without telling anyone. Every setting of Carve's own
// plugins is in the song already (PluginBinding.h). Call before saving the
// song, or comparing it with the one saved. No Edit is asked: the instances
// are the ones the sync keeps for the plugins' model ids (plugins::LiveShared).
void storeHostedPluginStates (const model::Song&);

// Every effect of the song: each generator's, each group's and return's, the
// master's and the mastering chain's.
void forEachEffect (const model::Song&, const std::function<void (model::Effect)>&);

// Keeps, of each generator's stored instrument states, only the one its type
// plays (see model::Generator::getInternalState). For a song that has just
// been loaded: it removes children without the undo manager, which is only
// harmless while there is no history that remembers where they were.
void dropStaleInstrumentStates (const model::Song& song);

// Singers synthesise their notes on worker threads (see UtauSinger), and a
// render started before they finish has holes where those notes go. Blocks
// until every singer the song's generators have is done, or the timeout
// passes; false if one was not.
bool waitForVoiceRenders (const model::Song&, int timeoutMs);

// The notes the song's singers have still to synthesise, so a GUI can say how
// far they have got.
int countPendingVoiceNotes (const model::Song&);

// A sampler generator's sounds, as setSamplerSounds takes them.
std::vector<plugins::SamplerSoundSpec> samplerSoundsOf (const model::Generator&);

} // namespace carve::sync
