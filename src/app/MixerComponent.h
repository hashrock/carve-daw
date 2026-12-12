#pragma once

#include <map>
#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "EffectParameterWindow.h"
#include "EffectSlotList.h"
#include "FaderLookAndFeel.h"
#include "LevelMeterView.h"
#include "PluginWindows.h"
#include "TouchUi.h"
#include "model/SongModel.h"

namespace te = tracktion;

namespace carve::app
{

// One channel strip per Generator: its CPU load, insert effect slots, post-fader level meter,
// volume fader, pan, mute and solo. A master strip is pinned to the right of
// them, carrying the Edit's master fader, its output meter and its insert
// chain.
//
// Generator edits go through the song model, not straight at the tracktion
// track, so they are undoable and saved in the .carve file like every other
// edit; EditSync pushes them on to the track. Only the meters read the engine
// directly.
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
    MixerComponent (te::Edit&, juce::UndoManager&);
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

    // Where the meters read while another engine plays the song (empty:
    // tracktion's measurers).
    void setPeakSource (PeakSource source)  { peakSource = std::move (source); }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    PeakSource peakSource;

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

    // An open editor window, keyed by effect id. The Plugin::Ptr is a strong
    // reference on purpose: removing the effect drops the track's own
    // reference, and an external plugin's editor component would then be
    // holding a freed AudioPluginInstance. Holding on keeps the plugin alive
    // until the window has gone -- which is why `window` is declared last, so
    // it is destroyed first.
    struct OpenEffectWindow
    {
        // Empty for a master insert: it belongs to no generator.
        juce::String generatorId;
        te::Plugin::Ptr plugin;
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

    // Matching a slot to its live plugin is sync::findEffectPlugin's job, for
    // every kind of owner: the mixer having had its own idea of where a
    // plugin lives is what closed a return's editor the moment it opened.
    void openEffectEditor (const juce::String& generatorId, const juce::String& effectId);
    SidechainPicker makeDuckerTriggerPicker (const juce::String& ownerId, const juce::String& effectId);
    void closeEffectWindow (const juce::String& effectId);

    // Drops any window whose plugin the model or EditSync has replaced or
    // taken away behind our back (an undo, a resync, another view).
    void closeStaleEffectWindows();

    te::Edit& edit;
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
