#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EditorHost.h"
#include "InstrumentEditorBase.h"
#include "KnobFlow.h"
#include "RecentMediaList.h"
#include "SoundButton.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The SFZ player's Inst tab: which .sfz, and the way to another, what it holds, a few knobs any
// instrument has a use for, the controls the instrument's author gave it
// (label_ccN), if any, and its keyswitched articulations, if any.
//
// The articulations are the instrument's switch keys with their names
// (sw_label). Clicking one plays its switch key and then a note, as a
// keyboard player would: the player takes the switch, and the note is heard
// in the new articulation. Which one plays is read back from the player, so
// a switch played from a keyboard or a pattern shows here too. Choosing an
// articulation per note belongs to the piano roll (docs/sfz.md); this list is
// what such a lane would offer.
//
// Like the SF2 player's editor, it reports gestures and shows the plugin's
// state; the file is the model's (GeneratorController).
class SfzEditor : public InstrumentEditorBase<plugins::SfzTarget>,
                  public juce::FileDragAndDropTarget,
                  private juce::ListBoxModel
{
public:
    std::function<void()> onLoadSfz;
    std::function<void (const juce::File&)> onSfzDropped;
    std::function<void (const juce::File&)> onRecentChosen;
    std::function<void()> onOpenSoundLibrary;
    std::function<std::vector<RecentMediaList::Item>()> getInstruments;   // the library's and the recent ones

    void setRecentItems (std::vector<RecentMediaList::Item> items)  { recent.setItems (std::move (items)); }
    void showRecentMedia (const EditorHost& host) override;

    explicit SfzEditor (plugins::PluginRef);
    ~SfzEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    juce::Point<int> getPreferredSize() const override  { return { 560, 556 }; }
    void fitTo (juce::Rectangle<int> area, int scrollBarThickness) override  { fill (area, scrollBarThickness, { 260, area.getWidth() < 420 ? 500 : 400 }); }

    static bool isSfzFile (const juce::File&);

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override  { setDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setDragOver (false); }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    int getNumRows() override  { return (int) articulations.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

    void refreshFromPlugin (plugins::SfzTarget&) override;
    void setDragOver (bool over);
    void showInstrumentMenu();
    void showInstrumentName();
    void showControls (const kernels::sfz::Instrument*);

    // A key the instrument plays, to hear an articulation by: the middle of
    // the keys its regions cover, past the switch keys.
    int previewKey() const;

    std::vector<kernels::sfz::Articulation> articulations;
    std::vector<std::pair<int, int>> playedRanges;   // each region's keys, for previewKey
    bool shownOnce = false;
    juce::File shownFile;
    juce::String shownError;
    int shownSwitch = -2;
    bool dragOver = false;

    SoundButton instrumentButton { "Instrument", TRANS ("Choose an instrument"),
                                   TRANS ("Choose what plays: an instrument from the sound library, one used lately, or an .sfz file") };
    juce::Label fileLabel, articulationTitle, hint;
    juce::ListBox list;
    KnobSection playKnobs { "PLAY" }, outKnobs { "OUT" };   // names, as every editor's boxes are
    KnobFlow controls { TRANS ("Instrument controls") };
    RecentMediaList recent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SfzEditor)
};

} // namespace carve::app
