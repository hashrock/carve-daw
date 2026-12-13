#pragma once

#include "PluginType.h"
#include "kernels/sampler/Sampler.h"

namespace carve::plugins
{

// The sampler behind the Sampler and Drum Kit generators: kernels::sampler,
// shown to tracktion through KernelPlugin. Its sounds come from the song, not
// from its own state; setSamplerSounds reads and hands them over.
using SamplerPlugin = PluginType<kernels::sampler::Sampler>;

// One sound as the song names it.
struct SamplerSoundSpec
{
    juce::File file;
    double startSeconds = 0.0;
    double playedSeconds = 0.0;   // 0: on to the end of the file
    int rootNote = 60, minNote = 0, maxNote = 127;
    float gainDb = 0.0f, pan = 0.0f;
};

// Hands the sounds to a sampler's Shared, loading what changed: the one kept
// for its model id (LiveShared), or a carve-core instance's (CorePlugin;
// false if `plugin` is not a sampler).
void setSamplerSounds (kernels::sampler::Sampler::Shared&, const std::vector<SamplerSoundSpec>&);
class CorePlugin;
bool setSamplerSounds (CorePlugin& plugin, const std::vector<SamplerSoundSpec>&);

} // namespace carve::plugins
