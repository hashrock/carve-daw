#pragma once

#include <memory>
#include <vector>

#include "PluginType.h"
#include "kernels/breakslicer/BreakSlicer.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The break slicer (kernels/breakslicer).
//
// What it plays is set from outside, like the SoundFont player: the sync
// hands it the model's file, cuts and playback rate (sync/LiveSync.h), and
// nothing of it is kept in its own tree.
//
// The loop is read once per file however many slicers play it, and read
// synchronously on the message thread, for the same reason the SoundFont
// player is: a render that started before it was in would open on silence.
// The loop and where it is cut (seconds, in order) into `shared`: the one
// the sync keeps for the generator's model id, which carve-core plays from.
// Re-reads the file only when it is a different one, or the same one
// rewritten since.
//
// repitchLoopBeats is how many beats the whole loop is when it is to be
// repitched -- played faster or slower so that it lasts that many of the
// song's beats at songBpm, pitch and all -- or 0 to play every slice as
// recorded. Returns why the file did not load, or empty. Message thread only.
// The loop in `file` as setBreakSource reads it (two channels; shared with
// whoever read it already, the same file rewritten since read afresh), or
// null for a file that is not there, that no codec here reads or that is
// too long for a loop. What carve-core is lent for a native slicer
// (CoreRender.cpp's lendLoop). Any thread.
std::shared_ptr<const kernels::breakslicer::Audio> readBreakFile (const juce::File& file);

juce::String setBreakSource (kernels::breakslicer::BreakSlicer::Shared&, const juce::File&,
                             const std::vector<double>& sliceStarts, double repitchLoopBeats, double songBpm);

// The slicer as carve-core plays it: kernels::breakslicer's description,
// with the sound from its Rust port (carve-core/src/instruments/
// break_slicer.rs, through kernels::RustPort), handed the loop through the
// kernel's Shared by its bridge.
using BreakPortKernel = kernels::Ported<kernels::breakslicer::BreakSlicer>;

struct BreakPlugin : PluginType<BreakPortKernel>
{
    using Slicer = kernels::breakslicer::BreakSlicer;
    using Audio = kernels::breakslicer::Audio;
    using Mode = Slicer::Mode;

    static constexpr int firstNote = Slicer::firstNote;
    static constexpr int maxTune = Slicer::maxTune;
    static constexpr const uint8_t (&sysexId)[3] = Slicer::sysexId;
};

} // namespace carve::plugins
