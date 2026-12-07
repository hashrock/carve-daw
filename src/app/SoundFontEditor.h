#pragma once

#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "RecentMediaList.h"
#include "plugins/SoundFontPlugin.h"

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
class SoundFontEditor : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::ListBoxModel,
                        private juce::Timer
{
public:
    std::function<void()> onLoadSoundFont;
    std::function<void (const juce::File&)> onSoundFontDropped;
    std::function<void (int bank, int program)> onPresetChosen;
    std::function<void (int note, int velocity)> onPreviewNote;
    std::function<void (const juce::File&)> onRecentChosen;

    // The fonts used lately, offered while this player has none.
    void setRecentItems (std::vector<RecentMediaList::Item> items)  { recent.setItems (std::move (items)); }

    explicit SoundFontEditor (plugins::SoundFontPlugin& player);

    ~SoundFontEditor() override;

    void paint (juce::Graphics& g) override;

    void resized() override;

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

    void choose (const plugins::SoundFontPlugin::Preset& preset);

    // After a beat: the preset reaches the plugin through the model and the
    // sync, and a note sent at once would play the one being left.
    void preview (const plugins::SoundFontPlugin::Preset& preset);

    //==============================================================================
    void timerCallback() override  { refreshFromPlugin(); }

    void refreshFromPlugin();

    void rebuildRows();

    void syncSelection (bool scroll);

    void setDragOver (bool over);

    // Gone with its track, which an undo of the generator's creation does.
    te::SafeSelectable<te::Plugin> plugin;

    plugins::SoundFontPlugin* player() const  { return dynamic_cast<plugins::SoundFontPlugin*> (plugin.get()); }

    std::vector<plugins::SoundFontPlugin::Preset> rows;   // the filtered list
    bool shownOnce = false;
    juce::File shownFile;
    juce::String shownError;
    int shownBank = -1, shownProgram = -1;
    bool updatingSelection = false;
    bool dragOver = false;

    juce::TextButton loadButton { TRANS ("Load SF2...") };
    juce::Label fileLabel, hint;
    juce::TextEditor filter;
    juce::ListBox list;
    RecentMediaList recent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoundFontEditor)
};

} // namespace carve::app
