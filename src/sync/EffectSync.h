#pragma once

#include <vector>

#include "EditSync.h"
#include "EffectChains.h"

// EditSync's insert effects: reconciling a chain against the model, and
// copying a live plugin's state back into the song.
namespace carve::sync::detail
{

bool isEffect (const te::Plugin&);

// The plugin EditSync built for the effect with this id, or null.
te::Plugin* findEffectPlugin (te::PluginList&, const juce::String& effectId);
te::Plugin* findEffectPlugin (te::AudioTrack&, const juce::String& effectId);

void syncEffectChain (te::Edit&, const sync::EffectChainSite&,
                      const std::vector<model::Effect>& keepAlso = {});

void syncEffects (te::Edit&, te::AudioTrack&, const model::Generator&);
void syncMasterBus (const model::Song&, te::Edit&);

// An internal plugin's state tree as the song keeps it.
juce::ValueTree captureInternalState (te::Plugin&, CaptureFor);
void captureEffectState (model::Effect, te::Plugin&, CaptureFor);

} // namespace carve::sync::detail
