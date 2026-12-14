#pragma once

#include <functional>
#include <optional>
#include <set>
#include <vector>

#include "Audition.h"
#include "TempoSequence.h"
#include "model/SongModel.h"
#include "plugins/DuckerDsp.h"

// What carve-core plays from beside the song's own trees, filled from the
// song alone. Each object is kept in
// plugins::LiveShared under the model id of the plugin it belongs to, where
// the core's instances (ModelInstances) and the editor windows find it.
namespace carve::sync
{

// Fills, for every plugin of `song`:
//   - an external plugin's instance (HostedInstance), made and restored from
//     the song's stored state if the id has none of that plugin; one kept
//     already plays on as it is, a state newer than the song's included;
//   - a break slicer's loop and cuts;
//   - a ducker's trigger times, from the Kick Designer it follows, as the
//     clips play (the playlist, or Pattern mode's `audition`);
//   - a sampler's sounds;
//   - at `sampleRate`, when it is known (above 0): an SF2 player's font and a
//     Kick Designer's rendered kick, which depend on the rate.
// Returns the keys it filled, so a caller that runs it again can let go of
// the ones the song no longer has (forgetLiveShared). Message thread.
std::set<juce::String> fillLiveShared (const model::Song&, const Audition* audition, double sampleRate);

// Only the ducker's trigger times, for a change that moves the clips but no
// plugin: a tempo change, an audition.
void syncDuckerTriggers (const model::Song&, const Audition* audition);

// When the notes of the Kick Designer `effect` follows start, as it plays
// them (the playlist, or Pattern mode's `audition`), sorted: what the sync
// hands a ducker's Shared, and what the core song hands carve-core when it
// plays the ducker itself (CoreSong.cpp). Empty when it follows none;
// nullopt when `effect` is not one that follows a kick.
std::optional<std::vector<plugins::ducker::Trigger>> duckerTriggersOf (const model::Song&, const model::Effect& effect,
                                                                       const TempoSequence&, const Audition* audition);

// Keeps the song's playing objects in step with it: fills them now, and
// again on every change to the song, coalesced to one per message-loop tick.
// What a playback of carve-core needs alive while the song is edited.
class LiveSync : private juce::ValueTree::Listener,
                 private juce::AsyncUpdater
{
public:
    explicit LiveSync (model::Song);
    ~LiveSync() override;

    // Pattern mode, as the playback plays it: the ducker's kick follows it.
    void setAudition (std::optional<Audition>);
    const std::optional<Audition>& getAudition() const  { return audition; }

    // The rate the playback runs at: what an SF2 font and a rendered kick
    // are made for.
    void setSampleRate (double);

    // Fills now, if a change is waiting: before a playback or an export
    // starts from the song.
    void flush();

    // An external plugin of the song changed itself: a knob in its own
    // window, a preset loaded inside it (latencyChanged: and its latency
    // with it). Nothing of the song changed; what is saved of the plugin
    // may have. Message thread.
    std::function<void (bool latencyChanged)> onHostedPluginChanged;

    // After each fill: an external plugin added to the song has its
    // instance from here on, for a window to show its editor.
    std::function<void()> onFilled;

private:
    model::Song song;
    std::optional<Audition> audition;
    double sampleRate = 0.0;
    std::set<juce::String> filled;

    void fill();
    void listenToHosted();
    void handleAsyncUpdate() override  { fill(); }

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { triggerAsyncUpdate(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override             { triggerAsyncUpdate(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override      { triggerAsyncUpdate(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override              { triggerAsyncUpdate(); }
    void valueTreeRedirected (juce::ValueTree&) override                               { triggerAsyncUpdate(); }

    JUCE_DECLARE_NON_COPYABLE (LiveSync)
};

} // namespace carve::sync
