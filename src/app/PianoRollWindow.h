#pragma once

#include <array>
#include "base/PerfProbe.h"
#include <cmath>
#include <iterator>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"
#include "Fonts.h"
#include "ActionBar.h"
#include "IconButton.h"
#include "PlayheadFollower.h"
#include "PencilTaps.h"
#include "PianoRollComponent.h"
#include "PianoRollRuler.h"
#include "PianoRollVelocityLane.h"
#include "PhonemeBand.h"
#include "PlayModeGlyphs.h"
#include "ReturnToStartKeys.h"
#include "ShortcutHelpBar.h"
#include "SingBar.h"
#include "TransposeMenu.h"

namespace carve::app
{

// The quantise settings, shown in a call-out from the toolbar button.
//
// Not in the toolbar itself: two sliders and a button do not fit beside
// everything already there, and quantise is a command rather than a mode --
// the panel is opened, aimed, fired and dismissed. What it aims is kept on the
// roll rather than here, so the Q key can repeat it with the panel shut.
class QuantisePanel : public juce::Component
{
public:
    QuantisePanel (double strength, double swing, const juce::String& gridName);

    std::function<void (double strength, double swing)> onApply;

    void resized() override;

private:
    juce::Label strengthHeader, swingHeader, unitLabel;
    juce::Slider strengthSlider, swingSlider;
    juce::TextButton applyButton { TRANS ("Apply") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (QuantisePanel)
};

// Lyrics in bulk, in a call-out from the toolbar's Lyrics button (or Cmd+L):
// a box of text poured over a run of notes, a lyric a note. It opens on what
// those notes sing now, so the same box types a song in and rewrites one; as
// it is typed, the notes show where it lands, and the ones with nothing to
// sing it with show struck through, before anything is written. Apply (or
// Cmd+Return) writes it as one undo step; Escape or a click away leaves the
// notes as they were.
class LyricsPanel : public juce::Component
{
public:
    LyricsPanel (const juce::String& text, voice::lyrics::Reading readingToUse, int numNotesToFill,
                 const juce::String& whichNotes, int hostWidth);

    ~LyricsPanel() override;

    std::function<void (const std::vector<juce::String>&)> onPreview, onApply;
    std::function<void()> onClosed;

    // Once it is on screen, which is when it can take the keyboard: what is
    // there is selected, so pasting a song over it replaces it whole.
    void visibilityChanged() override;

    void parentHierarchyChanged() override  { visibilityChanged(); }

    void resized() override;

    // The first refresh: the count and the preview for the text it opened on.
    void start()  { textChanged(); }

private:
    // Cmd+Return: TextEditor takes Return with any modifier as a new line.
    struct Editor : juce::TextEditor
    {
        std::function<void()> onCommandReturn;

        bool keyPressed (const juce::KeyPress& key) override;
    };

    void textChanged();

    void apply();

    void dismiss();

    voice::lyrics::Reading reading;
    int numNotes = 0;
    std::vector<juce::String> lyrics;
    bool focused = false;

    juce::Label header, hint, count;
    Editor editor;
    juce::TextButton applyButton { TRANS ("Apply") }, cancelButton { TRANS ("Cancel") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LyricsPanel)
};

// A singer's strip under the toolbar: what the pattern sings, read back as one
// line, and how many of its notes have no lyric yet. The line is the way in --
// a click (or Cmd+L) opens the Lyrics panel on it -- so typing a song in is
// in sight from the moment the roll opens, rather than behind a button.
class LyricsBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 32;

    std::function<void()> onEdit;

    LyricsBar();

    void show (const juce::String& text, int numNotes, int numWithout);

    juce::Rectangle<int> getFieldBounds() const  { return field.getBounds(); }

    void setEnabledForPattern (bool enabled)  { field.setEnabled (enabled); }

    // On a phone the lyrics get the room of the key that opens them.
    void setCompact (bool shouldBeCompact);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    juce::Rectangle<int> badgeBounds() const;

    // Looks like a text box, opens the panel: the panel is where lyrics are
    // typed, with the preview on the notes, so the strip never edits in place.
    struct Field : juce::Button
    {
        Field() : juce::Button ("Lyrics")  { setMouseCursor (juce::MouseCursor::IBeamCursor); }

        juce::String text;
        bool showsKey = true;

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override;
    };

    Field field;
    juce::Label status;
    bool compact = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LyricsBar)
};

// Content of the pattern editor window: a toolbar over a scrolling piano roll,
// with a velocity lane under it and a shortcut help bar along the bottom.
//
// The toolbar mixes two kinds of setting. The pattern name and length belong to
// the song, so they go through the model and the UndoManager; the tool, the
// zoom, the grid unit and the snap toggle are view state that only the roll
// cares about, so they never touch the model and are not undoable. Snap is
// remembered across launches, in a settings file of its own beside the
// mixer's and the browser's: whoever turns it off means it as a way of
// working, not as a choice about one pattern.
//
// The length is stepped in bars, which is how a pattern is thought about, but
// bars are not a property of a pattern: the model stores a length in beats, and
// the same pattern can be placed under two different time signatures. So the
// spinner names the signature it counts in -- the roll's, i.e. the one the song
// opens in -- the beat count is always spelled out beside it, and a song that
// does change signature says that its bars vary.
// A break slicer's strip under the toolbar: how notes play their slices.
// Three groups, left to right, in the order a note is shaped:
//
//   Play  how the slice sounds -- one button per mode, each showing the
//         mark the note will carry; a buzz's note and ramp beside it,
//         shown only while a buzz is what is chosen
//   Roll  restarting it -- the rate, then the hairpin and the climb (how
//         many semitones each restart moves on), shown only when there is
//         a roll to shape
//   Tune  up or down, in semitones
//
// and at the right, what all of it applies to: the selected notes, or with
// nothing selected the next note drawn, plus a reset back to a plain note.
// Reports choices; the roll applies them.
class PlayModeBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 30;

    using Mode = model::Note::PlayMode;
    using Dynamics = model::Note::RollDynamics;

    std::function<void (Mode)> onPlayModeChosen;
    std::function<void (int divisionsPerBeat)> onRetriggerChosen;
    std::function<void (int midiNote)> onBuzzPitchChosen;
    std::function<void (bool)> onBuzzRampChosen;
    std::function<void (int semitones)> onTuneChosen;
    std::function<void (Dynamics)> onRollDynamicsChosen;
    std::function<void (int semitones)> onRollStepChosen;
    std::function<void()> onReset;

    PlayModeBar();

    // What the roll says is shown: nothing lit for a setting the selected
    // notes differ on.
    void show (std::optional<Mode> mode, std::optional<int> retrigger, std::optional<int> buzzPitch,
               std::optional<bool> buzzRamped, std::optional<int> tune, std::optional<Dynamics> shape,
               std::optional<int> rollStep, int numSelected);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static int rollIdFor (int divisionsPerBeat)  { return divisionsPerBeat + 1; }

    // A whole number of semitones, -range..range, signed on screen.
    static void styleSemitoneStepper (juce::Slider& slider, int range);

    static void styleSegment (juce::Button& button, size_t index, size_t count);

    const std::array<Mode, 6> modes { Mode::forward, Mode::reverse, Mode::tapeStop,
                                      Mode::fadeIn, Mode::fadeOut, Mode::buzz };
    const std::array<Dynamics, 3> dynamics { Dynamics::flat, Dynamics::crescendo, Dynamics::decrescendo };

    juce::Label playHeader, rollHeader, tuneHeader, target;
    std::vector<std::unique_ptr<playmode::GlyphButton>> modeButtons, dynamicsButtons;
    juce::ComboBox buzzPitchBox, rollBox;
    juce::ToggleButton buzzRampToggle { TRANS ("Ramp") };
    juce::Slider tuneSlider, rollStepSlider;
    juce::TextButton resetButton { TRANS ("Reset") };

    bool showsBuzzOptions = false, showsDynamics = false, updating = false;
    std::vector<int> dividers;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayModeBar)
};

//==============================================================================
// The strip over the roll for an electric bass: how a note is reached from
// the one before -- left to the bass's own setting (Auto), plucked, hammered
// on (or pulled off) or slid to -- and what that applies to: the selected
// notes, or with nothing selected the next note drawn.
class TechniqueBar : public juce::Component
{
public:
    static constexpr int preferredHeight = 30;

    using Technique = model::Note::Technique;
    std::function<void (Technique)> onTechniqueChosen;
    std::function<void (double beats)> onSlideLengthChosen;
    std::function<void (double signedBeats)> onSlideOutChosen;

    TechniqueBar();

    void show (std::optional<Technique> technique, std::optional<double> slideLength,
               std::optional<double> slideOut, int numSelected);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static int lengthIdFor (double beats)  { return 1 + juce::roundToInt (beats * 1000.0); }
    static int outIdFor (double signedBeats)  { return 5000 + juce::roundToInt (signedBeats * 1000.0); }

    juce::ComboBox lengthBox, outBox;
    juce::Label outHeader;
    bool updating = false;

    static constexpr std::array<Technique, 4> techniques { Technique::automatic, Technique::pluck,
                                                          Technique::hammer, Technique::slide };
    juce::Label header, target;
    std::array<juce::TextButton, 4> buttons;
};

// The iPad's stand-in for right clicks and edge drags: a small bar under the
// selected notes while there are any. Two of its buttons are handles -- press
// and drag the four-way one and the selection moves with the finger, in time
// and in pitch; drag the other one sideways and every selected note gets
// longer or shorter -- and the rest are taps: duplicate, copy and cut (to
// paste from the toolbar here or in another generator's piano roll), delete,
// and a tick that lets go of the selection (a tap on the grid would draw a
// note). Each drag or edit is one step of undo. Only the touch build makes
// one (see PianoRollContent).
class NoteActionBar : public juce::Component
{
public:
    explicit NoteActionBar (PianoRollComponent& rollToEdit);

    static constexpr int preferredHeight = 40;
    static constexpr int preferredWidth = 7 * 40 + 2 * 3 + 8 + actionbar::doneGap;

    // After copy or cut, so the window can say where to paste.
    std::function<void()> onCopied;

    void resized() override;

    void paint (juce::Graphics& g) override;

private:
    // The squares are shared with the playlist's clip bar (see ActionBar.h).
    using Glyph = ActionPad::Glyph;
    using Pad = ActionPad;

    PianoRollComponent& roll;
    Pad moveHandle { Glyph::move, Pad::editColour };
    Pad stretchHandle { Glyph::stretch, Pad::editColour };
    Pad duplicateButton { Glyph::duplicate, Pad::editColour };
    Pad copyButton { Glyph::copy, Pad::editColour };
    Pad cutButton { Glyph::cut, Pad::editColour };
    Pad deleteButton { Glyph::remove, Pad::deleteColour };
    Pad doneButton { Glyph::done, Pad::doneColour };
};

class PianoRollContent : public juce::Component,
                         private juce::ValueTree::Listener
{
public:
    explicit PianoRollContent (juce::UndoManager& um);

    ~PianoRollContent() override;

    // The lyrics in bulk (LyricsPanel), on a singer's pattern.
    void showLyricsPanel();

    // The pattern's length by presses (PatternLengthPanel), in a call-out from
    // the ruler's handle, or with no place given from the toolbar.
    void showLengthPanel (std::optional<juce::Rectangle<int>> pointAt = {});

    // fired after a rename so the window can refresh its title bar
    std::function<void (const juce::String&)> onPatternRenamed;

    // What the toolbar starts with: the window's pattern picker, which is
    // the owner's, so the pattern and the tools that edit it share one line.
    void setToolbarLead (juce::Component* lead, int width);

    // A press on the ruler asked for the transport to move to this pattern
    // beat. Where that is in the song is the owner's problem: the editor has
    // no idea which placements the pattern has.
    std::function<void (double patternBeat)> onSeekPatternBeat;

    // Where in this pattern the transport currently is, worked out by the
    // owner from the playlist; nothing while it plays elsewhere.
    // With `follow` (playing, with following on) the roll scrolls to keep it
    // on screen.
    void setPlayheadBeat (std::optional<double> beat, bool follow = false);

    // Two fingers tapped the roll, and three (PianoRollComponent::onUndo).
    void setHistoryCallbacks (std::function<void()> undo, std::function<void()> redo);

    // The roll knows nothing about the engine, so whoever does supplies this.
    void setPreviewNoteCallback (std::function<void (int, int)> callback);

    // The song, for its time signatures alone -- the roll needs them for its
    // bar lines and the toolbar for the length spinner's unit. Until one
    // arrives both count 4/4, so the editor works with no song set.
    void setSong (model::Song newSong);

    // The sung pitch over the notes and the tool that draws it, for a UTAU
    // singer (see PianoRollComponent::setSingingVoice); null for any other.
    void setSingingVoice (std::function<std::optional<PianoRollComponent::SingingVoice>()> getter);

    // Lyrics on the notes, for a singing generator.
    void setShowsLyrics (bool shouldShow);

    void setLyricReading (voice::lyrics::Reading reading);

    void setLyricCheck (PianoRollComponent::LyricCheck check);

    // A UTAU singer's voicebank, for the phoneme band under the roll and the
    // sing bar over it; null for any other generator.
    void setPhonemeBank (std::function<std::shared_ptr<const voice::Voicebank>()> source, std::function<juce::String()> voiceColour = {});

    // The modelled English singer's, for the band alone (it has no sound
    // of a note's to adjust); null for any other generator.
    void setModelledPhonemes (std::function<std::optional<PhonemeBand::ModelledVoice>()> source);

    void updatePhonemeStrips();

    // What the lane under the roll can show for this generator (see
    // lanes::kindsFor). It goes back to whatever was last picked from its
    // menu, where that is on offer.
    void setLaneKinds (std::vector<lanes::Kind> kinds);

    // The technique bar and the notes' technique marks, for an electric bass.
    void setShowsTechniques (bool shouldShow);

    // The play-mode bar and the notes' play-mode marks, for a break slicer.
    void setShowsPlayModes (bool shouldShow);

    // The rows' names, for a drum generator; empty for everything else.
    void setDrumMap (std::map<int, PianoRollComponent::DrumRow> map);

    void setPattern (std::optional<model::Pattern> newPattern);

    // For a phone: the notes get the height the lane, the phoneme band and
    // the sing bar take, and the toolbar only what a finger comes for often.
    virtual void setCompact (bool shouldBeCompact);
    void setTool (PianoRollComponent::Tool tool)  { pianoRoll.setTool (tool); }
    void setLaneShown (bool);   // the lane, which compact puts away until its button is pressed

    // Open where there is something to see: on the notes when the pattern
    // has any, on a drum or slicer generator's rows when it has none, and
    // around middle C otherwise. Asked for when the window opens and whenever
    // the pattern or the generator's rows change; done as soon as the viewport
    // has its real size, which on the window's first showing comes later than
    // the ask -- and never again until the next ask, so it does not fight the
    // user's own scrolling.
    void scrollToContent();

    void scrollToContentIfReady();

    // The roll's part of the "..." menu (TransposeMenu.h).
    void addTransposeMenu (juce::PopupMenu& menu)  { transposeMenu.addTo (menu); }
    TransposeMenu& getTransposeMenu()              { return transposeMenu; }

    // The roll owns the tool keys, Backspace and the zoom keys, so it starts
    // with the keyboard rather than making the user click the grid first.
    // Only works once the window is on screen.
    void focusRoll();

    // The keys that zoom and scroll the roll, for its window to pass on when
    // the keyboard is with something else in it.
    bool handleViewKey (const juce::KeyPress& key)  { return pianoRoll.handleViewKey (key); }

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    // The toolbar is groups of controls that belong together: the pattern,
    // the tool, the grid, quantise. What belongs to one kind of generator --
    // lyrics, a slicer's play modes, a bass's techniques -- is a strip of its
    // own under it, so this line is the same for every generator. A window
    // too narrow for it all wraps whole groups rather than cutting the last
    // ones off.
    int toolbarRows = 1;
    bool compact = false;   // see setCompact
    int laneHeight() const  { return velocityLane.isVisible() ? PianoRollVelocityLane::preferredHeight : 0; }
    int toolbarHeight() const  { return toolbarRows * toolStrip::height; }

    static constexpr int separatorGap = 17;   // room for a divider between groups
    static constexpr int iconToolWidth = forTouch (30, touchTarget::button);  // a tool that is only a symbol
    juce::Array<juce::Rectangle<float>> toolbarSeparators;
    juce::Component* toolbarLead = nullptr;
    int toolbarLeadWidth = 0;

    // The zoom buttons, floating in the roll's bottom right corner, clear of
    // its scrollbars.
    struct ZoomCorner : juce::Component
    {
        void paint (juce::Graphics& g) override;

        void resized() override;

        static constexpr int width = 4 * toolStrip::zoomWidth + 6 + 8;
        static constexpr int height = toolStrip::buttonHeight + 8;
    };

    ZoomCorner zoomCorner;

    void layOutZoomCorner();

    void layOutToolbar();
    void layOutToolbarForPhone();
    static constexpr const char* snapKey = "snap";
    static constexpr const char* laneKey = "lane";
    static constexpr const char* rowZoomKey = "rowZoom";

    // Its own file rather than a second handle on the mixer's or the browser's:
    // two PropertiesFile objects on one path would each write the other's keys
    // back out stale. Same folder, so every setting the app has is in one
    // place (AppSettings.h).
    static std::unique_ptr<juce::PropertiesFile> createSettingsFile();

    // Keeps the ruler and the velocity lane over the part of the roll that is
    // actually on screen. Their width follows the viewport's visible area
    // rather than the whole component, so a vertical scrollbar appearing
    // cannot push either out of alignment with the grid between them.
    void updateStrips();

    // Opened from the toolbar button. The roll keeps the settings, so this is
    // only a way of aiming them: what it applies, Q afterwards repeats.
    void showQuantisePanel();

    // Opened from the toolbar button or Cmd+L, on the notes the roll says the
    // lyrics are for -- picked now, so selecting while the box is open does not
    // move them.

    // juce::Viewport only reports scrolling through this virtual, so the ruler
    // needs a subclass to hear about it.
    struct RollViewport : LeavesHomeViewport
    {
        std::function<void()> onVisibleAreaChanged;

        void visibleAreaChanged (const juce::Rectangle<int>&) override;
    };

    // Taken from the roll rather than restated, so the spinner and the bar
    // lines under it cannot disagree about where a bar ends.
    double getBeatsPerBar() const  { return pianoRoll.getBeatsPerBar(); }

    struct GridOption { const char* name; double beats; };
    static constexpr GridOption gridOptions[] = {
        { "1/4",   1.0 },
        { "1/8",   0.5 },
        { "1/16",  0.25 },
        { "1/32",  0.125 },
        { "1/8T",  1.0 / 3.0 },
        { "1/16T", 1.0 / 6.0 },
    };
    static constexpr int numGridOptions = (int) std::size (gridOptions);

    // Only the pattern's own properties matter here; note edits arrive on the
    // NOTE children and would just churn the toolbar text.
    void valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property) override;

    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override         {}
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  {}
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override          {}
    void valueTreeParentChanged (juce::ValueTree&) override                        {}

    void refreshFromPattern();

    void refreshLyricsBar();

    // Says what the spinner's bars are bars *of*, and what the length is in the
    // unit the model actually stores. Bars are the natural way to nudge a
    // pattern longer, but they are a reading of a length rather than the length
    // itself: this pattern may also be placed under a signature whose bar is a
    // different number of beats, and when the song has any signature changes at
    // all the note says so rather than implying the bar count travels with it.
    void updateLengthUnit();

    void updateToolStrip();

    // The help bar describes what works *here, now*: the entries change with
    // the tool, with the selection, and with a modifier the user is already
    // holding, because that modifier decides what the next drag will do.
    void updateShortcutBar();

    // Under the selection while there is one, from its left edge -- where it
    // stays put while a stretch drags the right edge -- or above it where
    // there is no room below. Always inside the roll's visible area, so a
    // selection scrolled out of view still has its bar at the nearest edge.
    void updateNoteBar();

    void refreshPlayModeBar();

    // The selection's timing, and for a single note the sound it sings and
    // whether UTAU had to squeeze it against the note before -- read from the
    // band's own layout, so the bar says what the band shows.
    void refreshSingBar();

    juce::UndoManager& undoManager;
    std::unique_ptr<juce::PropertiesFile> settings;   // flushes itself on destruction
    std::optional<model::Pattern> pattern;
    std::optional<model::Song> song;
    TimeSigWatcher timeSigWatcher;

    juce::Label gridHeader;
    juce::ComboBox gridBox;
    IconButton snapButton { "", Icon::magnet };
    IconButton drawToolButton { "", Icon::pencil }, selectToolButton { "", Icon::select };
    LatchedKeyButtons latchedKeys;   // the touch build's eraser
    PencilTapTarget pencilTaps { *this, [this] (PencilTapTarget::Does does) { pencilTapped (does); } };
    void pencilTapped (PencilTapTarget::Does);
    void pickTool (PianoRollComponent::Tool);

    // The touch build's paste: the copied notes onto the playhead (see
    // PianoRollComponent::pasteAtPlayhead). On the desktop Cmd+V pastes at
    // the pointer and this is not shown.
    IconButton pasteButton { "", Icon::paste };

    // A line over the top of the roll, for a moment: why Transpose moved
    // nothing, and in the touch build, which has no shortcut bar to say it,
    // how the paste goes after a copy or with nothing to paste.
    struct Hint : juce::Component
    {
        Hint()  { setInterceptsMouseClicks (false, false); }
        void paint (juce::Graphics& g) override;
        juce::String text;
    };

    Hint hint;
    int hintToken = 0;   // which showing a timed hide is for

    void showHint (const juce::String& text);
    void hideHint();
    void layOutHint();
    IconButton pitchToolButton { "", Icon::pitchCurve };
    IconButton laneButton { "", Icon::noteLane };   // compact only, where the lane is away until asked for
    IconButton zoomOutButton { "", Icon::zoomOut }, zoomInButton { "", Icon::zoomIn };
    IconButton rowsShorterButton { "", Icon::rowsShorter }, rowsTallerButton { "", Icon::rowsTaller };
    shortcuts::WithKeyInTooltip<juce::TextButton> quantiseButton { TRANS ("Quantise") };
    LyricsBar lyricsBar;
    RollViewport viewport;
    PianoRollComponent pianoRoll;
    TransposeMenu transposeMenu { pianoRoll, [this] (const juce::String& text) { showHint (text); } };
    PianoRollRuler ruler { pianoRoll };
    PianoRollVelocityLane velocityLane { pianoRoll };
    PhonemeBand phonemeBand { pianoRoll };
    ShortcutHelpBar shortcutBar;
    PlayModeBar playModeBar;
    TechniqueBar techniqueBar;
    SingBar singBar;
    std::unique_ptr<NoteActionBar> noteBar;   // the touch build only
    PlayheadFollower playheadFollower;
    bool autoScrollPending = true;            // see scrollToContent
    std::optional<juce::Point<int>> autoScrolledTo;
};

} // namespace carve::app
