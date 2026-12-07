#pragma once

#include "EditSync.h"

// EditSync's automation lanes and modifiers, which name the parameter they
// drive the same way: the fader pair, the instrument, or an insert effect by
// its id.
namespace carve::sync::detail
{

// Both take the generator tracks, in the order of getSoundingGenerators.
void syncAutomation (const model::Song&, te::Edit&, const juce::Array<te::AudioTrack*>& tracks);
void syncModifiers (const model::Song&, const juce::Array<te::AudioTrack*>& tracks);

} // namespace carve::sync::detail
