#pragma once

#include "PluginType.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/sampler/Sampler.h"

namespace carve::plugins
{

// The sampler behind the Sampler and Drum Kit generators: kernels::sampler's
// description, played by its Rust port (carve-core/src/instruments/sampler.rs,
// through kernels::RustPort), which carve-core plays as a CorePlugin. Its
// sounds come from the song, not from its own state; setSamplerSounds reads
// them and hands them over through the kernel's Shared, which the port's
// bridge passes on.
using SamplerPortKernel = kernels::Ported<kernels::sampler::Sampler>;
using SamplerPlugin = PluginType<SamplerPortKernel>;

// One sound as the song names it.
struct SamplerSoundSpec
{
    juce::File file;
    double startSeconds = 0.0;
    double playedSeconds = 0.0;   // 0: on to the end of the file
    int rootNote = 60, minNote = 0, maxNote = 127;
    float gainDb = 0.0f, pan = 0.0f;
};

// A sound file's audio, decoded once and shared while anyone holds it (a
// second kit with the same samples, a resync that keeps a sound's file, what
// carve-core is lent for a native sampler: CoreRender.cpp's lendAudio). A
// file rewritten since is read afresh. Null for a file that is not there or
// that no codec here reads. Any thread.
std::shared_ptr<const kernels::sampler::AudioData> readSamplerFile (const juce::File&);

// Hands the sounds to a sampler's Shared, loading what changed: the one kept
// for its model id (LiveShared), or a carve-core instance's (CorePlugin;
// false if `plugin` is not a sampler).
void setSamplerSounds (kernels::sampler::Sampler::Shared&, const std::vector<SamplerSoundSpec>&);
class CorePlugin;
bool setSamplerSounds (CorePlugin& plugin, const std::vector<SamplerSoundSpec>&);

} // namespace carve::plugins
