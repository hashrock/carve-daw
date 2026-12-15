#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "DrumPadGrid.h"
#include "EditorHost.h"
#include "GeneratorSplit.h"
#include "TouchUi.h"
#include "IconButton.h"
#include "InstrumentEditor.h"
#include "PianoRollWindow.h"
#include "PresetManager.h"
#include "RecentMediaList.h"
#include "model/SongModel.h"
#include "TouchUi.h"

namespace carve::voice { class Voicebank; }

namespace carve::app
{

// The pattern picker: which of the generator's patterns is being edited, and
// the gestures that make more of them.
//
// Patterns are named things now rather than cells of a fixed A1..D9 grid, so
// the list is as long as the user has made it and every entry says what it is.
// What the grid was actually good for -- reaching another pattern, or a copy
// of this one, without stopping to think -- is kept by the two buttons: New
// and Clone both name their result themselves and select it on the spot, so
// neither ever opens a dialog.
class PatternPicker : public juce::Component
{
public:
    PatternPicker();

    std::function<void (const juce::String& patternId)> onPatternPicked;
    std::function<void()> onNewPattern;
    std::function<void()> onClonePattern;
    std::function<void (juce::Rectangle<int> screenArea)> onPatternMenu;   // screen coords

    // A finger's button on a touch screen; the toolbar is that tall there too.
    static constexpr int buttonSize = forTouch (26, touchTarget::button);
    static constexpr int preferredHeight = buttonSize;

    void setFromGenerator (const std::optional<model::Generator>& generator,
                           const juce::String& selectedPatternId);

    // It sits at the head of the piano roll's toolbar, at this width.
    static constexpr int preferredWidth = 190 + 4 + 3 * buttonSize;

    void resized() override;

private:
    juce::ComboBox patterns;
    IconButton newButton { "", Icon::plus }, cloneButton { "", Icon::clone },
               menuButton { "", Icon::menu };
    juce::StringArray patternIds;   // parallel to the combo's items

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PatternPicker)
};

//==============================================================================
// The Inst tab's content: whichever editing surface the generator offers.
// A 4OSC gets our editor, an external plugin its own hosted inline, a drum
// kit its 16 pads, a plain sampler its Load Sample chooser; an audio row just
// says what it is. The model edits behind the pads, the sample button and the
// built-in editors live in GeneratorController -- this view only reports
// gestures to its EditorHost and shows state.
//
// A plain sampler's whole surface takes a file drop, the way a pad does: the
// Load Sample button is the same gesture with a chooser in it, and a browser
// drag that has to find a button is a drag that misses.
class InstrumentView : public juce::Component,
                       public juce::FileDragAndDropTarget
{
public:
    // The pads, the built-in editors and a tapped pad audition through
    // this, the same route as the piano roll's previews.
    std::function<void (int note, int velocity)> onPreviewNote;

    // Fired when what the view would like to be has changed: a new editor was
    // put up, or a plugin's own UI changed its size. The window fits itself
    // around it (see GeneratorWindow::fitToInstrument).
    std::function<void()> onPreferredSizeChanged;

    // What the view wants to be, when it is showing something with a size of
    // its own: a plugin's editor plus the preset bar, or one of the built-in
    // editors at its natural size. Nothing for the pads and the sampler, which
    // take whatever they are given.
    std::optional<juce::Point<int>> getPreferredSize() const;

    // What the view cannot be laid out smaller than: a plugin's editor and
    // the pads, which have no scrolling of their own. Smaller than this, the
    // window's split view scrolls the view instead of squeezing it. Nothing
    // for the rest, which fit or scroll whatever they are given.
    std::optional<juce::Point<int>> getMinimumSize() const;

    // A plugin can resize its own editor (a collapsible panel, a zoom menu);
    // this is where that arrives. Only a change of *size* counts -- resized()
    // below moves the editor to centre it, and that must not come back round
    // as a request to fit the window again.
    void childBoundsChanged (juce::Component* child) override;

    // Every gesture goes to host, which must outlive the view.
    InstrumentView (EditorHost& host, juce::UndoManager& undoManager);

    // Only a plain sampler takes a drop on the view itself; a drum kit's
    // drops belong to its pads, which are a target of their own.
    bool isInterestedInFileDrag (const juce::StringArray& files) override;

    void fileDragEnter (const juce::StringArray&, int, int) override  { setSampleDragOver (true); }
    void fileDragExit (const juce::StringArray&) override             { setSampleDragOver (false); }

    void filesDropped (const juce::StringArray& files, int, int) override;

    void paint (juce::Graphics& g) override;

    ~InstrumentView() override;

    // The static half of a retarget: which surface to show. The dynamic half
    // (pad states, the sampler's sound name) is refresh(), called on every
    // model change as well. The editors find what they edit from the
    // generator alone, and a drum kit's pads what lights them (the counts
    // kept for its model id, plugins::LiveShared::monitorKey).
    void setGenerator (const std::optional<model::Generator>& generator);

    // Pad states and the sampler's sound name, pushed on every model refresh
    // so a drop or an undo shows up while the window is open.
    void refresh (const std::optional<model::Generator>& generator,
                  const juce::String& selectedPatternId);

    void resized() override;

private:
    // A drum kit's instrument is a sampler plugin too, so the view is picked
    // from the generator's type, never from the plugin's.
    enum class Kind { none, instrument, sampler, drumKit, visualSampler, audio };

    static Kind kindFor (const std::optional<model::Generator>& generator);

    void showInfo (const juce::String& text);

    void setSampleDragOver (bool over);

    void clearEditors();

    void selectPad (int pad);

    void refreshPadControls();

    EditorHost& host;
    juce::Rectangle<int> padPanelBounds;
    juce::File padSourceFile;
    juce::Time padSourceStamp;
    double padFileSeconds = 0.0;
    double padSourceSeconds = 0.0;
    int selectedPad = 0;
    std::optional<model::Generator> currentGenerator;
    juce::Label padTitle;
    std::array<juce::Label, 3> padLabels;
    std::array<juce::Slider, 3> padControls;
    Kind shownKind = Kind::none;
    juce::String shownGeneratorId;
    juce::String shownEditorType;
    juce::ValueTree shownState;
    // An external instrument's instance, held while its editor is up: the
    // editor is the instance's.
    std::shared_ptr<plugins::HostedInstance> shownHosted;
    juce::UndoManager& undoManager;
    juce::Rectangle<int> lastEditorSize;
    juce::Label info;
    DrumPadGrid pads;
    juce::TextButton loadSampleButton { TRANS ("Load Sample...") };
    RecentMediaList recentSamples;
    juce::Label sampleName, dropHint;
    // The sampler's page in the interactive help (HelpLink.h), for the
    // Sampler and the Drum Kit, which play through it.
    juce::TextButton samplerHelpButton { "?" };
    bool sampleDragOver = false;
    BarScrolledViewport viewport;
    // The built-in instrument's editor, whichever it is (see
    // createInstrumentEditor), talked to only as an InstrumentEditor.
    std::unique_ptr<InstrumentEditor> builtInEditor;
    std::unique_ptr<PresetBar> presetBar;
    std::unique_ptr<juce::AudioProcessorEditor> externalEditor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InstrumentView)
};

//==============================================================================
// One window per selected generator, Orion-style: a header with Inst /
// Piano Roll tabs over whichever view the tab picks. Replaces the separate
// pattern-editor and instrument windows.
//
// Or, with Settings > Generator window turned on, split: no tabs, the
// instrument above the roll, so a knob can be turned with the notes it plays
// in sight. The window follows the setting as soon as it changes (it listens
// to the settings file). The app's own requests to show one side (a
// double-click on a row asks for the instrument, the playlist for the roll)
// then keep the split.
class GeneratorWindow : public juce::DocumentWindow,
                        private juce::ChangeListener
{
public:
    enum class Tab { instrument, pianoRoll };

    // The pattern picker and the Inst tab report their gestures to host,
    // which must outlive the window.
    GeneratorWindow (juce::UndoManager& um, EditorHost& host,
                     std::function<void()> onCloseCallback,
                     std::function<bool (const juce::KeyPress&)> keyHandler);

    // The roll's ruler asked for the transport to move to this pattern beat;
    // mapping that into a song position is the owner's job.
    std::function<void (double patternBeat)> onSeekPatternBeat;

    // Where in the edited pattern the transport currently is, or nothing
    // while it plays somewhere this pattern is not placed.
    // `follow`: the roll scrolls to keep it on screen.
    void setPlayheadPatternBeat (std::optional<double> beat, bool follow = false);

    ~GeneratorWindow() override;

    // Brings that side into view: the tab, or, while the window is split,
    // the split view (which shows it already).
    void showTab (Tab tab);

    GeneratorView getView() const  { return view; }

    void setPreviewNoteCallback (std::function<void (int, int)> callback);

    void setSong (model::Song song);

    // The dynamic state: the picker's list and selection, and the Inst tab's
    // pad states and sample name. Cheap and editor-free, so it is safe to call
    // on every model refresh -- a pattern made, cloned, renamed or deleted
    // while the window is open shows up here.
    void updatePatterns (const std::optional<model::Generator>& generator,
                         const juce::String& selectedPatternId);

    // The same, with the pronouncing dictionary handed to voice::vocal when
    // it is an English bank: what its words are read with, in the roll as
    // by the singer.
    std::shared_ptr<const voice::Voicebank> voicebankWithDictionary (const juce::File& folder);

    // The voicebank in a folder, parsed again only when the folder changes.
    std::shared_ptr<const voice::Voicebank> voicebankAt (const juce::File& folder);

    // What the roll marks silent notes by: the generator's voicebank, read
    // from the model's folder rather than from the plugin, which only has it
    // once the sync after a change has run. Parsed again only when the folder
    // changes.
    PianoRollComponent::LyricCheck lyricCheckFor (const std::optional<model::Generator>& generator);

    // Which rows of the roll are sounds, for the two generators whose notes
    // are not pitches. Rebuilt on every refresh, so a sample dropped on a pad
    // names its lane straight away.
    static std::map<int, PianoRollComponent::DrumRow>
        buildDrumMap (const std::optional<model::Generator>& generator);

    // The whole retarget in one call: the picker's list, the Inst view's
    // editor, and the roll's pattern.
    void setGenerator (const std::optional<model::Generator>& generator,
                       std::optional<model::Pattern> pattern,
                       const juce::String& title);

    void closeButtonPressed() override;

    bool keyPressed (const juce::KeyPress& key) override;

private:
    static constexpr int tabsHeight = GeneratorTabBar::height;

    // The roll's share of a split window when it first opens: its toolbar,
    // ruler and lane, and about an octave and a half of rows.
    static constexpr int splitRollHeight = 440;

    // Narrower than this and the header's tabs and picker would not fit,
    // however small the plugin's editor is.
    static constexpr int minContentWidth = 520;

    void updateTitle (const juce::String& patternName);

    // Sizes the window to the instrument being shown -- a plugin's own UI is a
    // fixed picture, and a window that is bigger leaves it floating in dark
    // space while a smaller one cuts it off. On the Inst tab it fits the
    // window to the instrument; split, it only grows the window to make room
    // for it; behind the roll it leaves the window alone, since an editor
    // arriving there must not yank the roll about.
    void fitToInstrument();

    // The window's content size for the split view: the instrument at its
    // own size above the roll at splitRollHeight, as wide as the wider.
    juce::Point<int> splitContentSizeWanted() const;

    // The current view's size, kept to come back to (the user's, when they
    // resized the window).
    void rememberViewSize();

    // Shows a view: Inst or Piano Roll from the tabs, split from the setting.
    void setView (GeneratorView view);

    // The tabs' height over the body: none while split, which has no tabs.
    int headerHeightFor (GeneratorView v) const  { return v == GeneratorView::split ? 0 : tabsHeight; }

    // The settings file changed: Settings may have turned the split on or off.
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void applySplitSetting();

    // Resizes the content, capped at what the display can show, and keeps the
    // window on the screen if growing it would have pushed it off.
    void setContentSizeOnScreen (juce::Point<int> size);

    struct Content : public juce::Component
    {
        Content();

        void resized() override;

        GeneratorTabBar header;   // hidden while split
        InstrumentRollSplit body;
    };

    juce::File checkedVoicebankFolder;
    std::shared_ptr<const voice::Voicebank> checkedVoicebank;
    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    juce::String titlePrefix;
    juce::PropertiesFile& appSettings;
    GeneratorView view = GeneratorView::pianoRoll;
    bool splitPreferred = false;   // Settings > Generator window, read from appSettings
    bool hasRoll = true;           // false for a generator that plays no patterns
    juce::Point<int> rollContentSize;
    std::optional<juce::Point<int>> splitContentSize;   // once the split has been shown
    bool fitting = false;   // a resize of our own doing, not the user's

    PatternPicker patternPicker;   // shown at the head of the roll's toolbar
    Content content;
    InstrumentView instrumentView;
    PianoRollContent rollContent;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorWindow)
};

} // namespace carve::app
