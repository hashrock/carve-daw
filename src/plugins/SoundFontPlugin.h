#pragma once

#include <memory>
#include <vector>

#include "PluginType.h"
#include "SoundFontKernel.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The SF2 player: SoundFontKernel's description (and its reading of fonts,
// with TinySoundFont), played by its Rust port (carve-core/src/instruments/
// soundfont, through kernels::RustPort), handed views into the fonts the
// kernel's Shared holds.
using SoundFontPortKernel = kernels::Ported<soundfont::SoundFontKernel>;

// The SF2 player.
//
// What it plays is set from outside: the sync hands it the model's file and
// preset (see Generator::getSoundFontFile), so nothing is saved with the
// plugin and its own tree carries no settings.
//
// A font is read once per file however many generators play it. A General
// MIDI font is the usual reason to have one at all -- its piano on one
// generator, its bass on the next, its kit on a third -- and each of those
// re-reading a 100MB file would be three copies of it in memory. Every
// player playing the same file shares its samples and keeps only its own
// voices and channel state (TinySoundFont's tsf_copy).
//
// Loading is synchronous, on the message thread, for the same reason the
// renderer has to wait for a sampler's files before it starts: a render that
// began before the font was in would open on silence.
struct SoundFontPlugin : PluginType<SoundFontPortKernel>
{
    using Preset = soundfont::Preset;
    using Font = soundfont::Font;
};

class CorePlugin;

// Points a core SF2 player (CorePlugin.h) with a Shared of its own at a
// font and one of its presets: the source is made at the rate it is prepared
// for. Re-reads the file only when it is a different file (or the same one,
// rewritten since); a preset change on the same font just retunes the
// channel. A preset the font does not have falls back to its first. False
// for a plugin of another type.
bool setSoundFontSource (CorePlugin&, const juce::File&, int bank, int program);

} // namespace carve::plugins
