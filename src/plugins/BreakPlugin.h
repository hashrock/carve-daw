#pragma once

#include <memory>
#include <vector>

#include "KernelPlugin.h"
#include "kernels/breakslicer/BreakSlicer.h"

namespace carve::plugins
{

// The break slicer (kernels/breakslicer), shown to tracktion through
// KernelPlugin.
//
// What it plays is set from outside, like the SoundFont player: EditSync
// hands it the model's file, cuts and playback rate on every sync, and
// nothing of it is kept in its own tree.
//
// The loop is read once per file however many slicers play it, and read
// synchronously on the message thread, for the same reason the SoundFont
// player is: a render that started before it was in would open on silence.
// The loop and its cuts into `shared`, as BreakPlugin::setSource takes them,
// for whichever plays from that Shared: the app's plugin, or carve-core with
// the one the sync keeps for the generator's model id (sync/LiveSync.h).
// Re-reads the file only when it is a different one, or the same one
// rewritten since. Returns why the file did not load, or empty. Message
// thread only.
juce::String setBreakSource (kernels::breakslicer::BreakSlicer::Shared&, const juce::File&,
                             const std::vector<double>& sliceStarts, double repitchLoopBeats, double songBpm);

class BreakPlugin : public KernelPlugin<kernels::breakslicer::BreakSlicer>
{
public:
    using Slicer = kernels::breakslicer::BreakSlicer;
    using Audio = kernels::breakslicer::Audio;
    using Mode = Slicer::Mode;

    static constexpr int firstNote = Slicer::firstNote;
    static constexpr int maxTune = Slicer::maxTune;
    static constexpr const uint8_t (&sysexId)[3] = Slicer::sysexId;

    explicit BreakPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

    static const char* getPluginName()  { return NEEDS_TRANS ("Break Slicer"); }

    bool takesAudioInput() override  { return false; }
    int getNumOutputChannelsGivenInputs (int) override  { return 2; }

    // The loop and where it is cut (seconds, in order). Re-reads the file
    // only when it is a different one, or the same one rewritten since.
    //
    // repitchLoopBeats is how many beats the whole loop is when it is to be
    // repitched -- played faster or slower so that it lasts that many of the
    // song's beats at songBpm, pitch and all -- or 0 to play every slice as
    // recorded. Message thread only.
    void setSource (const juce::File&, const std::vector<double>& sliceStarts,
                    double repitchLoopBeats, double songBpm);

private:
    juce::String loadError;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BreakPlugin)
};

} // namespace carve::plugins
