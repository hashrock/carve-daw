#pragma once

#include "KernelPlugin.h"
#include "kernels/sampler/Sampler.h"
#include "model/SongModel.h"

namespace carve::plugins
{

// The sampler behind the Sampler and Drum Kit generators: kernels::sampler,
// shown to tracktion through KernelPlugin. Its sounds come from the song, not
// from its own state; setSamplerSounds reads and hands them over.
using SamplerPlugin = KernelPlugin<kernels::sampler::Sampler>;

// One sound as the song names it.
struct SamplerSoundSpec
{
    juce::File file;
    double startSeconds = 0.0;
    double playedSeconds = 0.0;   // 0: on to the end of the file
    int rootNote = 60, minNote = 0, maxNote = 127;
    float gainDb = 0.0f, pan = 0.0f;
};

// Reads each sound's file (once: a file several sounds are cut from, or one
// read before and unchanged on disk, is shared) and hands the set to the
// audio thread. Message thread. Does nothing if the sounds are what the
// plugin already has.
void setSamplerSounds (SamplerPlugin&, const std::vector<SamplerSoundSpec>&);

// The same, into any sampler kernel's Shared: the plugin's own, or
// carve-core's (CorePlugin; false if `plugin` is not a sampler).
void setSamplerSounds (kernels::sampler::Sampler::Shared&, const std::vector<SamplerSoundSpec>&);
class CorePlugin;
bool setSamplerSounds (CorePlugin& plugin, const std::vector<SamplerSoundSpec>&);

// What a Sampler or Drum Kit generator's sounds say, as the sampler takes them.
std::vector<SamplerSoundSpec> samplerSoundsOf (const model::Generator&);

// What setSamplerSounds handed over, for the message thread to show.
const std::vector<kernels::sampler::Sampler::Shared::Summary>& getSamplerSounds (SamplerPlugin&);

} // namespace carve::plugins
