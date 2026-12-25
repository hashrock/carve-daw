#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EditorHost.h"
#include "InstrumentEditorBase.h"
#include "RecentMediaList.h"
#include "SoundButton.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The SF2 player's Inst tab: which font, and which of its presets. A GM font
// has a couple of hundred presets, so the list is the whole of the editor and
// a filter sits over it -- typing "bass" is quicker than scrolling for it.
//
// The view reports gestures and shows the plugin's state; the edits are the
// model's (GeneratorController), and the plugin learns them from the sync.
// That round trip is why the list is refreshed from a timer rather than right
// after a click: the plugin is the one that knows which preset ended up
// playing, a fallback included, and it knows a beat after the model does.
class SoundFontEditor : public InstrumentEditorBase<plugins::SoundFontTarget>,
                        public juce::FileDragAndDropTarget,
                        private juce::ListBoxModel
{
public:
    std::function<void()> onLoadSoundFont;
    std::function<void (const juce::File&)> onSoundFontDropped;
    std::function<void (int bank, int program)> onPresetChosen;
    std::function<void (const juce::File&)> onRecentChosen;
    std::function<void()> onOpenSoundLibrary;
    std::function<std::vector<RecentMediaList::Item>()> getSoundFonts;   // the library's and the recent ones

    // The fonts used lately, offered while this player has none.
    void setRecentItems (std::vector<RecentMediaList::Item> items)  { recent.setItems (std::move (items)); }

    void showRecentMedia (const EditorHost& host) override;

    explicit SoundFontEditor (plugins::PluginRef);

    ~SoundFontEditor() override;

    void paint (juce::Graphics& g) override;

    void resized() override;

    juce::Point<int> getPreferredSize() const override  { return { 560, 480 }; }
    void fitTo (juce::Rectangle<int> area, int scrollBarThickness) override  { fill (area, scrollBarThickness, { 260, 260 }); }

    // Only .sf2 files: an audio file dropped here is a sampler's, and taking
    // it would mean silently failing to load it as a font.
    static bool isSoundFontFile (const juce::File& file);

    bool isInterestedInFileDrag (const juce::StringArray& files) override;

    void fileDragEnter (const juce::StringArray&, int, int) override  { setDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setDragOver (false); }

    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    //==============================================================================
    int getNumRows() override  { return (int) rows.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override;

    // Arrow keys move the selection, which is choosing too: stepping down a
    // list hearing each preset is how a font gets browsed.
    void selectedRowsChanged (int row) override;

    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

    void choose (const plugins::SoundFontTarget::Preset& preset);

    // After a beat: the preset reaches the plugin through the model and the
    // sync, and a note sent at once would play the one being left.
    void preview (const plugins::SoundFontTarget::Preset& preset);

    //==============================================================================
    void refreshFromPlugin (plugins::SoundFontTarget&) override;

    void rebuildRows();

    void syncSelection (bool scroll);

    void setDragOver (bool over);

    void showFontMenu();
    void showFontName();

    std::vector<plugins::SoundFontTarget::Preset> rows;   // the filtered list
    bool shownOnce = false;
    juce::File shownFile;
    juce::String shownError;
    int shownBank = -1, shownProgram = -1;
    bool updatingSelection = false;
    bool dragOver = false;

    SoundButton fontButton { "SoundFont", TRANS ("Choose a SoundFont"),
                             TRANS ("Choose what plays: a SoundFont from the sound library, one used lately, or an .sf2 file") };
    // The player's page in the interactive help (HelpLink.h).
    juce::TextButton helpButton { "?" };
    juce::Label fileLabel, hint;
    juce::TextEditor filter;
    juce::ListBox list;
    RecentMediaList recent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoundFontEditor)
};

} // namespace carve::app
