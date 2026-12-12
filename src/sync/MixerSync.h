#pragma once

#include "EditSync.h"

// EditSync's mixer and routing: faders, mute and solo, the group and return
// busses, sends, and what feeds a sidechain or a ducker.
namespace carve::sync::detail
{

void applyPanLaw (const model::Song&, te::VolumeAndPanPlugin&);
void applyMixerState (const model::Song&, const model::Generator&, te::AudioTrack&);
void applyRouting (const model::Song&, te::Edit&, te::AudioTrack&, const model::Generator&);

void syncGroups (const model::Song&, te::Edit&);
void syncReturns (const model::Song&, te::Edit&);
void syncSends (const model::Song&, te::Edit&, te::AudioTrack&, const model::Generator&);

// The generator tracks, in the order of getSoundingGenerators.
void syncSidechains (const model::Song&, const juce::Array<te::AudioTrack*>& tracks);

void syncDuckers (const model::Song&, te::Edit&, const Audition* audition);

} // namespace carve::sync::detail
