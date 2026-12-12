#pragma once

#include "plugins/LiveShared.h"
#include "plugins/UtauSinger.h"
#include "sync/CoreSong.h"
#include "sync/LiveSync.h"
#include "sync/ModelInstances.h"

namespace carve::test
{

// What the app does to a song as it is edited, as far as a singer goes: what
// LiveSync keeps beside it, and the song carve-core plays made again from it
// a message-loop tick after each change (MainComponent::coreSongChanged), which
// is when the singers are handed their notes to prepare (CoreSong.h).
class SongPreparer : private juce::ValueTree::Listener,
                     private juce::AsyncUpdater
{
public:
    explicit SongPreparer (model::Song songToPrepare) : song (std::move (songToPrepare)), liveSync (song)
    {
        song.state.addListener (this);
        prepare();
    }

    ~SongPreparer() override
    {
        cancelPendingUpdate();
        song.state.removeListener (this);
    }

    // The UTAU singer of `generatorId`, once a pass has made it.
    plugins::UtauSinger* findUtauSinger (const juce::String& generatorId) const
    {
        return plugins::UtauSinger::forKey (plugins::LiveShared::instrumentKey (generatorId)).get();
    }

private:
    model::Song song;
    sync::LiveSync liveSync;

    void prepare()
    {
        liveSync.flush();
        sync::ModelInstances instances (song);
        juce::StringArray skipped;
        juce::ignoreUnused (sync::coreSongOf (song, 48000.0, {}, instances, skipped));
    }

    void handleAsyncUpdate() override  { prepare(); }
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { triggerAsyncUpdate(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override             { triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override      { triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override              { triggerAsyncUpdate(); }
};

} // namespace carve::test
