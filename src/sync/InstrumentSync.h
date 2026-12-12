#pragma once

#include "EditSync.h"
#include "plugins/SamplerPlugin.h"

// EditSync's internals live in carve::sync::detail, one header per thing they
// reconcile (instruments, effects, the mixer, automation, clips); EditSync.cpp
// says in what order they run. Nothing outside src/sync includes them.
namespace carve::sync::detail
{

// The instrument at the head of a generator's track: built for the
// generator's type, kept when it is already the right one, and fed what the
// model says it plays (its sounds, font, loop or voicebank).
void ensureInstrument (te::Edit&, te::AudioTrack&, const model::Song&, const model::Generator&);

// Deletes every instrument plugin on the track, and nothing else.
void removeInstruments (te::AudioTrack&);

te::Plugin* findInstrument (te::AudioTrack&);

// Whether every sampler has read the files its sounds name (see
// flushSamplerLoads and countSamplerSounds).
bool samplerSoundsAreLoaded (te::Edit&);

// What a Sampler or Drum Kit generator's sounds say, as the sampler takes
// them: for the Edit's sampler and for carve-core's.
std::vector<plugins::SamplerSoundSpec> samplerSoundsOf (const model::Generator&);

} // namespace carve::sync::detail
