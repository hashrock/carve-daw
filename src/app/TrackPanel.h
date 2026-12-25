#pragma once

#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ChannelStrip.h"
#include "FaderLookAndFeel.h"
#include "PanelTooltipWindow.h"
#include "RecordPanel.h"
#include "VideoShapeSwitch.h"
#include "model/SongModel.h"

namespace carve::app
{

// The selected track's channel strip, beside the playlist: its level, pan,
// mute and solo, effects, sends and where it goes, without opening the
// mixer. It takes the clip panel's place while no clip is selected
// (MainComponent), and is the mixer's own strip laid out wide, so what is
// done in one shows in the other.
class TrackPanel : public juce::Component,
                   private juce::ValueTree::Listener,
                   private juce::AsyncUpdater
{
public:
    explicit TrackPanel (juce::UndoManager&);
    ~TrackPanel() override;

    void setSong (model::Song);

    // The track to show; an id the song has not got shows nothing.
    void setGenerator (const juce::String& generatorId);

    // Once a display tick.
    void updateMeter (const PeakSource&);

    // Hands the strip's effect slots what opens an effect's window
    // (EffectWindows::wire). Set before a song is.
    std::function<void (EffectSlotList&, const juce::String& ownerId)> onWireEffects;

    // Over an audio track's strip: what it is recorded from. Without a source
    // there is none. Told when what it shows has changed.
    void setRecordSource (RecordPanel::Source);
    void recordSourceChanged()  { recordPanel.refresh(); }
    // The panel is in sight: when it goes, so does a level looked at in it.
    bool isShowingRecordPanel() const;

    // The name was double-clicked, as on the playlist and in the mixer.
    std::function<void (const juce::String& generatorId)> onOpenGenerator;

    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override  { peakIsOld = true; }

private:
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree&) override           { childListChanged (parent); }
    void valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree&, int) override    { childListChanged (parent); }
    void valueTreeChildOrderChanged (juce::ValueTree& parent, int, int) override            { childListChanged (parent); }
    void valueTreeParentChanged (juce::ValueTree&) override                                 {}
    void handleAsyncUpdate() override  { rebuild(); }
    void childListChanged (const juce::ValueTree& parent);

    // Rebuilding destroys the fader, so it must not happen while one is
    // dragged: only for another track, or when the returns its send rows are
    // made from change. Everything else is refreshed in place.
    void rebuild();
    void showGroup();
    bool isOwn (const juce::ValueTree& tree) const;

    juce::UndoManager& undoManager;
    FaderLookAndFeel faderLookAndFeel;   // outlives the strip it draws
    model::Song song { model::Song::create ("Untitled") };
    juce::String shownId;

    RecordPanel recordPanel;
    bool canRecord = false;
    juce::Viewport viewport;
    std::unique_ptr<ChannelStrip> strip;
    // Of a track with no strip, a video track: what is the whole video's
    // rather than the track's, but this is the one place on a phone that is
    // about the video at all.
    juce::Label title, note;
    VideoShapeSwitch shapeSwitch;

    // The peak kept for this meter is from when it last asked, a track or a
    // clip ago: the next one is thrown away.
    bool peakIsOld = true;

    PanelTooltipWindow tooltipWindow { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackPanel)
};

} // namespace carve::app
