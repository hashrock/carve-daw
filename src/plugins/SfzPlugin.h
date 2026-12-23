#pragma once

#include <memory>

#include "PluginType.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/sfz/SfzKernel.h"

namespace carve::plugins
{

// The SFZ player: kernels::sfz::SfzKernel's description, played by its Rust
// port (carve-core/src/instruments/sfz.rs, through kernels::RustPort), handed
// views into the source the kernel's Shared holds. In a song carve-core
// plays, it plays natively: its patch names the file and the load is lent
// (CoreRender.cpp's lendSfz).
//
// What it plays is set from outside, like the SF2 player's: the sync hands it
// the generator's .sfz (Generator::getSfzFile), so nothing but its knobs --
// any instrument's, and the controllers this one's author named -- is saved
// with the plugin.
//
// Reading is synchronous, on the message thread, for the reason the SF2
// player's is: a render that began before the samples were in would open on
// silence. Each sample is decoded once however many regions, players or
// instruments name it (readSamplerFile's cache).
using SfzPortKernel = kernels::Ported<kernels::sfz::SfzKernel>;
using SfzPlugin = PluginType<SfzPortKernel>;

// An .sfz read with its samples. A sample that is missing or unreadable
// leaves its regions silent and is counted in `missing`.
struct SfzLoad
{
    juce::File file;
    std::shared_ptr<const kernels::sfz::Instrument> instrument;
    std::vector<std::shared_ptr<const kernels::sampler::AudioData>> audio;   // per region
    juce::StringArray missing;   // samples, as the file names them
    juce::String error;          // empty when the file was read
};

// The file read now, or shared from the last read of it if it has not been
// rewritten since. Message thread (or a render's worker).
std::shared_ptr<const SfzLoad> loadSfz (const juce::File&);

// A Source for the kernel from a load (null: silence), its regions indexed.
// The source's owner is the load.
std::shared_ptr<const kernels::sfz::Source> makeSfzSource (const std::shared_ptr<const SfzLoad>&, std::uint64_t serial);

// Hands a player's Shared the file's instrument, reading what changed: the
// Shared kept for its model id (LiveShared), or a carve-core instance's own.
// Returns what the editor should say of it: empty when it loaded (or there is
// no file), else why it plays nothing or plays without some samples.
juce::String setSfzSource (kernels::sfz::SfzKernel::Shared&, const juce::File&);

class CorePlugin;

// The same for a core SFZ player with a Shared of its own. False for a
// plugin of another type.
bool setSfzSource (CorePlugin&, const juce::File&);

} // namespace carve::plugins
