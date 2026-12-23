#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "ChannelStrip.h"
#include "EffectWindows.h"
#include "FaderLookAndFeel.h"
#include "LevelMeterView.h"
#include "TouchUi.h"
#include "model/SongModel.h"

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
    MixerComponent (juce::UndoManager&, EffectWindows&);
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

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    PeakSource peakSource;

    // The strips only the mixer has; a track's own is ChannelStrip.
    class MasterStrip;
    class ReturnStrip;
    class GroupStrip;

    // As slim as the fader, its scale and the M / S keys allow; an effect's
    // name in an insert slot is cut short before the strip grows for it.
    static constexpr int stripWidth = forTouch (96, 128);   // wider for a finger on a touch screen
    static constexpr int minHeight = 300;

    // The gap that sets the master apart from the generators it sums.
    static constexpr int masterGap = 68;   // wide enough for the add-return button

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

    void generatorListChanged (const juce::ValueTree& parent);
    void effectListChanged (const juce::ValueTree& parent);

    // Every strip whose chain lives under an owner id in the song -- the
    // generators', groups' and returns', in that order. Not the master, which
    // listens to its own corner of the tree.
    std::vector<MixerStrip*> getChainStrips() const;

    juce::UndoManager& undoManager;
    EffectWindows& effectWindows;

    // Declared before the strips so it outlives them: every slider on them
    // is drawn by it.
    FaderLookAndFeel faderLookAndFeel;

    model::Song song { model::Song::create ("Untitled") };

    std::vector<std::unique_ptr<ChannelStrip>> strips;
    std::unique_ptr<MasterStrip> masterStrip;
    std::vector<std::unique_ptr<ReturnStrip>> returnStrips;
    std::vector<std::unique_ptr<GroupStrip>> groupStrips;
    juce::TextButton addReturnButton { "+ Return" };
    bool masteringMode = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerComponent)
};

} // namespace carve::app
