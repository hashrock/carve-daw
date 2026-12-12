#pragma once

#include <functional>
#include <set>

#include <optional>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"
#include "PluginBinding.h"

namespace te = tracktion;

namespace carve::sync
{

// One-shot, idempotent sync of the whole song model into a tracktion Edit:
//  - tempo -> TempoSequence
//  - each Generator -> AudioTrack + whatever instrument its type calls for
//  - each Playlist placement -> MidiClip filled from the referenced Pattern
// Patterns stay first-class in the model; clips are disposable expansions,
// so editing a pattern updates every placement on the next sync.
//
// An "audio" generator is the exception at both ends: its track hosts no
// instrument, and its placements become WaveAudioClips pointing straight at
// the files. Those are matched by id and updated in place rather than rebuilt,
// because re-inserting one re-reads the file and cuts what it is playing.
//
// rebuildInstruments throws away every generator track's instrument first, so
// each comes back from what the song says rather than from whatever the track
// had. The Edit outlives the song in the app -- loading a file rebinds a new
// EditSync to the same Edit, tracks and all -- and an instrument left over
// from the previous song would otherwise be taken for this one's and keep
// its old patch. EditSync passes this on its first sync only.
// Pattern mode: instead of the playlist, one pattern per generator -- the one
// its window last showed -- each placed at beat zero on its own track, so the
// user hears the patterns being worked on together and nothing else, Orion's
// Pattern/Song switch. The transport loops over the longest of them and the
// shorter ones repeat to fill that, so a one-bar hat pattern keeps going under
// a four-bar bass line the way it would on the playlist. A generator with no
// entry here plays nothing.
struct Audition
{
    struct Entry
    {
        juce::String generatorId, patternId;
        bool operator== (const Entry&) const = default;
    };

    // At most one entry per generator; the sync only ever looks a generator's
    // own entry up, so order is immaterial but kept in generator order by the
    // caller for stable value comparison.
    std::vector<Entry> entries;

    bool operator== (const Audition&) const = default;

    const Entry* findEntry (const juce::String& generatorId) const
    {
        for (const auto& entry : entries)
            if (entry.generatorId == generatorId)
                return &entry;

        return nullptr;
    }
};

// The loop Pattern mode runs: the longest auditioned pattern's length, which
// the others repeat to fill. Zero when no entry names a pattern with any
// length. One definition, so the clips the sync builds and the loop range
// the transport bar sets can never disagree about it.
double auditionLengthBeats (const model::Song& song, const Audition& audition);

void syncSongToEdit (const model::Song& song, te::Edit& edit, bool rebuildInstruments = false,
                     const Audition* audition = nullptr);

// Reads each external plugin's state (its getStateInformation blob) back into
// the song: the one setting a plugin keeps outside the song, since a plugin's
// own window changes it without telling anyone. Every setting of Carve's own
// plugins is in the song already (PluginBinding.h). Call before saving the
// song, or comparing it with the one saved. No Edit is asked: the instances
// are the ones the sync keeps for the plugins' model ids (plugins::LiveShared).
void storeHostedPluginStates (const model::Song&);

// Every effect of the song: each generator's, each group's and return's, the
// master's and the mastering chain's.
void forEachEffect (const model::Song&, const std::function<void (model::Effect)>&);

// Keeps, of each generator's stored instrument states, only the one its type
// plays (see model::Generator::getInternalState). For a song that has just
// been loaded: it removes children without the undo manager, which is only
// harmless while there is no history that remembers where they were.
void dropStaleInstrumentStates (const model::Song& song);

// Samplers pick their sounds up out of their own state from a message-loop
// callback, so anything that renders straight after syncing would get silence.
// A GUI's loop delivers that callback on its own a moment later; a headless
// caller has to ask for it, and must do so before rendering.
void flushSamplerLoads (te::Edit& edit);

// Singers synthesise their notes on worker threads (see UtauPlugin), and a
// render started before they finish has holes where those notes go. Blocks
// until every singer in the edit is done, or the timeout passes; false if one
// was not. flushSamplerLoads waits for these too.
bool waitForVoiceRenders (te::Edit& edit, int timeoutMs);

// The same two, counted rather than waited for, so a GUI can say how far
// they have got: the samplers' sounds whose files are read, of those that
// name one, and the notes the singers have still to synthesise.
struct SoundsLoaded
{
    int loaded = 0, total = 0;
};

SoundsLoaded countSamplerSounds (te::Edit& edit);
int countPendingVoiceNotes (te::Edit& edit);

// Keeps an Edit continuously in sync with a song model: any change to the
// song tree triggers a debounced (coalesced per message-loop tick) full
// resync. Message thread only.
class EditSync : private juce::ValueTree::Listener,
                 private juce::AsyncUpdater,
                 private juce::Timer
{
public:
    EditSync (model::Song songToWatch, te::Edit& targetEdit);
    ~EditSync() override;

    void resyncNow();

    // Whether the song has changed since the Edit last caught up with it. A
    // capture then would read tracks that still belong to the old song.
    bool isResyncPending() const  { return isUpdatePending() || isTimerRunning(); }

    // Switches between the playlist and the auditioned patterns (see Audition),
    // and resyncs on the spot: a mode switch should be heard on the next beat.
    // Compared by value, so handing over the same list again costs nothing --
    // the owner rebuilds it on every selection change without checking.
    void setAudition (std::optional<Audition> newAudition);
    const std::optional<Audition>& getAudition() const  { return audition; }

    // Mastering mode: whether the song's mastering chain is heard (see
    // model::MasteringChain and sync::setMasteringActive). Resyncs on the
    // spot, like setAudition; switching it off bypasses the chain's plugins,
    // which takes their CPU and their latency out of playback at once.
    void setMasteringActive (bool);
    bool isMasteringActive() const;

    // Fired after every full sync. The views that hold a pointer into the
    // Edit -- the generator window's instrument editor above all -- are
    // told about a model change before the sync that acts on it has run
    // (both arrive through the message loop), so a window opened on a
    // generator that was just added finds no track to look at yet. This is
    // where it gets to look again.
    std::function<void()> onSynced;

    // Fired after anything this changes in the Edit: a full sync and every
    // cheap path (a fader, a send, the tempo, an automation point). For a
    // reader of the whole Edit that must follow it all -- carve-core's
    // playback (CorePlayback), which reads the song from the Edit again.
    // Several may come in one message-loop tick; gather them.
    std::function<void()> onEditChanged;

    // storeHostedPluginStates for this song. Call before saving it.
    void storeHostedPluginStates();

    // The history Carve's plugins write their settings through, once the sync
    // has pointed them at the song (PluginBinding.h). Null: no undo.
    void setUndoManager (juce::UndoManager*);

    // Re-reads one audio placement's file from disk. A resync deliberately
    // leaves a wave clip it has already built alone, so a file re-exported
    // under the same name keeps playing as it was: this is the one way to
    // make the engine look again. Not a model change -- nothing in the song
    // is different, only the bytes on disk -- so it is not undoable and does
    // not dirty the document. Also the way to pick up a file that was missing
    // when the song loaded and has since been put back.
    void reloadAudioClip (const juce::String& placementId);

private:
    // True until the first sync has run: see syncSongToEdit's rebuildInstruments.
    bool firstSync = true;

    std::optional<Audition> audition;

    // A full resync tears down and rebuilds every MIDI clip, which glitches
    // playback. Mixer moves arrive continuously while a fader is dragged and
    // only ever touch track plugins, so they take a cheap path instead.
    void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property) override
    {
        // The transport reads the loop range off the model itself, so nothing
        // here has to change for it; the play mode is the app's to act on
        // (setAudition), not this tree's.
        if (tree.hasType (model::ids::SONG)
             && (model::Song::isLoopProperty (property) || model::Song::isTransportModeProperty (property)))
            return;

        if (binding)
            return;

        // A Carve plugin's setting (a knob, a preset, an undo of either): the
        // plugin follows the song's tree, nothing else moves.
        if (const auto pluginState = findEnclosingPluginState (tree); pluginState.isValid())
        {
            followPluginState (pluginState, pluginState == tree ? &property : nullptr);
            return;
        }

        // A tempo or signature change moves every clip but changes none of
        // them, and a marker drag writes once per beat crossed.
        if (tree.hasType (model::ids::TEMPO) || tree.hasType (model::ids::TIMESIG))
        {
            applyTempoOnly();
            return;
        }

        // Dragging an automation point writes once per mouse move, and a
        // curve rewrite touches only plugin state -- no graph rebuild.
        if (tree.hasType (model::ids::PT) || tree.hasType (model::ids::AUTOCURVE))
        {
            applyAutomationOnly();
            return;
        }

        // Send knobs and return faders arrive continuously while dragged, and
        // only ever touch plugin parameters -- same cheap path as the mixer.
        if (tree.hasType (model::ids::SEND)
             || (tree.hasType (model::ids::RETURN) && property != model::ids::busNumber))
        {
            applySendsAndReturnsOnly();
            return;
        }

        // A group's fader is the same kind of continuous move a generator's
        // is; everything else about a group -- its name, what is in it --
        // changes the graph and takes the full resync below.
        if ((tree.hasType (model::ids::GENERATOR) && model::Generator::isMixerProperty (property))
             || (tree.hasType (model::ids::GROUP) && model::Group::isMixerProperty (property)))
            applyMixerStateOnly();
        else
            scheduleResync();
    }

    void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override       { childListChanged (parent); }
    void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override { childListChanged (parent); }

    // Adding or removing an automation point is a child event on its lane;
    // everything else structural still takes the full resync.
    void childListChanged (const juce::ValueTree& parent)
    {
        if (binding)
            return;

        if (const auto pluginState = findEnclosingPluginState (parent); pluginState.isValid())
        {
            followPluginState (pluginState, nullptr);
            return;
        }

        if (parent.hasType (model::ids::AUTOCURVE) || parent.hasType (model::ids::AUTOMATION))
            applyAutomationOnly();
        else
            scheduleResync();
    }
    void valueTreeChildOrderChanged (juce::ValueTree& parent, int, int) override
    {
        if (const auto pluginState = findEnclosingPluginState (parent); pluginState.isValid() && ! binding)
            followPluginState (pluginState, nullptr);
        else
            scheduleResync();
    }
    void valueTreeParentChanged (juce::ValueTree&) override                             {}

    void handleAsyncUpdate() override  { resyncNow(); }

    // A full resync while playing rebuilds the playback graph as well, and a
    // note being dragged changes the song on every pointer move -- a hundred
    // and twenty a second on an iPad -- so one resync a move left the roll
    // trailing the finger. While the transport runs, resyncs are let through
    // at most once per interval: the first at once, the rest gathered into
    // one at the interval's end. Stopped, every change resyncs on the next
    // message-loop tick as before.
    void scheduleResync();
    void timerCallback() override  { resyncNow(); }

    static constexpr int playingResyncIntervalMs = 150;
    juce::uint32 lastResyncMs = 0;

    // The cheap paths below match generators to tracks by position, which
    // holds only once the Edit has caught up with the song's layout. While a
    // full resync is still due -- the tick after a generator came or went,
    // which one undo replaying several changes does not wait for, or the
    // Timer of a playing transport -- the tracks may be the old song's: a
    // fader then moved another generator's track, and a tempo change put an
    // audio generator's clips on a bus track, where nothing took them off.
    // So the change is left to that resync, which applies it with the rest
    // (spec/editsync.qnt).
    bool leaveToPendingResync()
    {
        if (! isResyncPending())
            return false;

        scheduleResync();
        return true;
    }

    void editChanged()  { if (onEditChanged) onEditChanged(); }

    // Points Carve's plugins at their trees in the song (PluginBinding.h).
    void bindPlugins();
    void followPluginState (const juce::ValueTree& pluginState, const juce::Identifier* property);

    juce::UndoManager* undoManager = nullptr;
    bool binding = false;

    // The model ids of the plugins the song played at the last bind: what
    // this sync keeps shared for them (plugins::LiveShared), and lets go of
    // when a plugin leaves the song.
    std::set<juce::String> sharedKeys;

    void applyMixerStateOnly();
    void applyTempoOnly();
    void applySendsAndReturnsOnly();
    void applyAutomationOnly();

    model::Song song;
    te::Edit& edit;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditSync)
};

} // namespace carve::sync
