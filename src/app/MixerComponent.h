#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "EffectParameterWindow.h"
#include "EffectSlotList.h"
#include "FaderLookAndFeel.h"
#include "LevelMeterView.h"
#include "PluginWindows.h"
#include "TouchUi.h"
#include "model/SongModel.h"
#include "sync/Audition.h"

namespace carve::plugins
{
class HostedInstance;
}

namespace carve::app
{

// One channel strip per Generator: its CPU load, insert effect slots, post-fader level meter,
// volume fader, pan, mute and solo. A master strip is pinned to the right of
// them, carrying the Edit's master fader, its output meter and its insert
// chain.
//
// Generator edits go through the song model, so they are undoable and saved
// in the .carve file like every other edit; carve-core plays them from the
// song. Only the meters read the engine directly.
//
// The master strip carries two chains: the master's own effects, and under
// them the mastering chain, which is heard only in mastering mode (see
// model::MasteringChain). Its header is the mode's switch.
//
// Sized to its content — put it in a Viewport.
class MixerComponent : public juce::Component,
                       private juce::ValueTree::Listener,
                       private juce::AsyncUpdater,
                       private juce::Timer
{
public:
    explicit MixerComponent (juce::UndoManager&);
    ~MixerComponent() override;

    void setSong (model::Song newSong);

    // Fired when adding or removing a generator has changed how wide the
    // strips need to be, so the containing window can re-fit itself.
    std::function<void()> onContentWidthChanged;

    // A strip's name label was double-clicked: open that generator's window,
    // the same way a double click on the playlist's row label does. The mixer
    // is where you look at a generator's level, so it wants the same way in.
    std::function<void (const juce::String& generatorId)> onOpenGenerator;

    // Mastering mode, which the master strip's mastering header shows and
    // switches. The app owns it (it outlives the mixer window): a click asks
    // through onMasteringModeChanged, and the answer comes back here.
    void setMasteringMode (bool on);
    std::function<void (bool on)> onMasteringModeChanged;

    // Where the meters read: carve-core's playback (empty: silent).
    void setPeakSource (PeakSource source)  { peakSource = std::move (source); }

    // Where the playhead is, in seconds into the song: the tempo an effect's
    // window draws in (the Ducker's beat) is the song's there. Empty: the
    // song's start.
    void setPlayheadSource (std::function<double()> source)  { playheadSeconds = std::move (source); }
    // The transport's loop in seconds while it loops, empty while it does
    // not: an effect's look-ahead preview holds the whole loop. Empty: no loop.
    void setLoopSource (std::function<juce::Range<double>()> source)  { loopSeconds = std::move (source); }
    // What playback plays in place of the playlist (Pattern mode), so an
    // effect's look-ahead preview renders what is heard. Empty: the playlist.
    void setAuditionSource (std::function<std::optional<sync::Audition>()> source)  { auditionSource = std::move (source); }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    PeakSource peakSource;
    std::function<double()> playheadSeconds;
    std::function<juce::Range<double>()> loopSeconds;
    std::function<std::optional<sync::Audition>()> auditionSource;

    // What every strip shares -- the insert chain, the fader and its readout
    // -- and the four kinds built on it.
    class Strip;
    class ChannelStrip;
    class MasterStrip;
    class ReturnStrip;
    class GroupStrip;

    // As slim as the fader, its scale and the M / S keys allow; an effect's
    // name in an insert slot is cut short before the strip grows for it.
    static constexpr int stripWidth = forTouch (96, 128);   // wider for a finger on a touch screen
    static constexpr int minHeight = 300;

    // The gap that sets the master apart from the generators it sums.
    static constexpr int masterGap = 68;   // wide enough for the add-return button

    // An open editor window, keyed by effect id, with what it was opened on:
    // one of Carve's effects by its PLUGIN tree in the song, an external one
    // by the instance the sync keeps for its model id. The window is stale
    // once the song has a different one (an undo, a new instrument, a plugin
    // reloaded). The instance is a strong reference on purpose: the sync lets
    // go of it when the effect is removed, and the editor would then be
    // holding a freed AudioPluginInstance -- which is why `window` is
    // declared last, so it is destroyed first.
    struct OpenEffectWindow
    {
        juce::ValueTree state;
        std::shared_ptr<plugins::HostedInstance> hosted;
        std::unique_ptr<juce::DocumentWindow> window;
    };

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged (juce::ValueTree& parent, int, int) override;
    void valueTreeParentChanged (juce::ValueTree&) override  {}

    void handleAsyncUpdate() override  { rebuildStrips(); }
    void timerCallback() override;

    // Rebuilding destroys the strips, so it must not happen while a fader is
    // being dragged: only generator list changes come through here, never
    // mixer property changes.
    void rebuildStrips();

    // The menu a strip's group button opens: none, the groups there are, or a
    // new one. Making a group is what putting a track in one does -- there is
    // no other way to make an empty one, because an empty one does nothing.
    void showGroupMenu (const juce::String& generatorId, juce::Rectangle<int> screenArea);
    void assignToGroup (const juce::String& generatorId, const juce::String& groupId);

    void generatorListChanged (const juce::ValueTree& parent);
    void effectListChanged (const juce::ValueTree& parent);

    // Every strip whose chain lives under an owner id in the song -- the
    // generators', groups' and returns', in that order. Not the master, which
    // listens to its own corner of the tree.
    std::vector<Strip*> getChainStrips() const;

    // Hands a slot list what it cannot know: how to open an effect's editor,
    // and what to let go of before one is removed.
    void wireEffectSlots (Strip&);
    void wireEffectSlots (EffectSlotList&, const juce::String& ownerId);

    // An effect is found by its id in the song, whatever chain it is on
    // (sync::forEachEffect visits every one): the mixer having had its own
    // idea of where an effect lives is what once closed a return's editor
    // the moment it opened.
    std::optional<model::Effect> findEffect (const juce::String& effectId) const;
    void openEffectEditor (const juce::String& ownerId, const juce::String& effectId);
    EffectGraphContext makeGraphContext (const juce::String& ownerId, const juce::String& effectId);
    SidechainPicker makeDuckerTriggerPicker (const juce::String& ownerId, const juce::String& effectId);
    void closeEffectWindow (const juce::String& effectId);

    // Drops any window whose effect the song has replaced or taken away
    // behind our back (an undo, a resync, another view).
    void closeStaleEffectWindows();

    juce::UndoManager& undoManager;

    // Declared before the strips so it outlives them: every slider on them
    // is drawn by it.
    FaderLookAndFeel faderLookAndFeel;

    model::Song song { model::Song::create ("Untitled") };

    std::vector<std::unique_ptr<ChannelStrip>> strips;
    std::unique_ptr<MasterStrip> masterStrip;
    std::vector<std::unique_ptr<ReturnStrip>> returnStrips;
    std::vector<std::unique_ptr<GroupStrip>> groupStrips;
    juce::TextButton addReturnButton { "+ Return" };
    std::map<juce::String, OpenEffectWindow> effectWindows;
    bool masteringMode = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerComponent)
};

} // namespace carve::app
