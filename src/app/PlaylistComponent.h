#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "PlayheadFollower.h"
#include "LongPress.h"
#include "TouchUi.h"
#include "ActionBar.h"
#include "IconButton.h"
#include "NudgeTransactions.h"
#include "SelectionModifiers.h"
#include "RowMeters.h"
#include "VolumeFaderPopup.h"
#include "ShortcutHelpBar.h"
#include "model/SongModel.h"

namespace carve::app
{

// Song timeline: one row per Generator, pattern placements as blocks.
//
// Two tools, picked from the strip in the header band (or with B / E):
//   paint   left-drag lays the row's current pattern into empty bars, and
//           the clips it lays become the selection
//   select  left-drag on empty space rubber-band selects
// In both tools a left click on a clip selects it (⌘ or ⇧ extends the
// selection), dragging it moves the whole selection in time, ⌘-dragging it
// moves a copy of the selection, a right click on the selection deletes all
// of it, and so does Backspace; a double click asks the host to open that
// pattern in the editor; right-drag (or alt-drag) erases. Holding ⇧ is the
// select tool for as long as it is held, and with the paint tool up the ⇧
// rubber band may start on a clip as well as on empty space, since a painted
// section leaves no empty bar to start one from. The piano roll reads every
// one of these gestures the same way: SelectionModifiers.h is the list.
//
// A clip carries two handles: the chevron in its top-right corner swaps which
// of the generator's patterns it plays, and the grip on its right edge resizes
// the pattern itself in whole bars, and every clip that was playing it at its
// full length follows (see patternLengthFollowers). Repeating a pattern is
// just painting it again, so that is not what the edge is for. ⌘-dragging the
// same grip resizes the placement instead (the whole selection, when the clip
// is part of it): a clip shorter than its pattern is cut off, a longer one
// repeats it, and the repeats are drawn as dividers. The chevron's menu offers
// the pattern resize as a one-off, plus putting a clip back to its pattern's
// length.
//
// An "audio" generator's row holds files rather than patterns. Those are drawn
// as their waveform, they have no pattern to swap and no transpose (that would
// mean pitch-shifting), and their one handle is the same right-edge grip, which
// trims the placement by the beat rather than the bar. Dropping audio files anywhere on the grid
// places them: onto an audio row when the drop lands on one, onto a new audio
// generator otherwise.
//
// The header band holds the tool strip, the zoom control, the tempo lane and
// the bar ruler. Dragging the ruler sets the song's loop range; the lane above
// it holds the song's tempo and time signature changes, one marker each.
//
// Bars come from the model, never from a constant: a 3/4 section draws
// three-beat bars, and everything that snaps to a bar - painting, the loop
// range, a file drop - follows the same lines the ruler numbers.
//
// Selection is pure UI state: it lives here and never reaches the model, so
// selecting never dirties the document or triggers a resync.
//
// In Pattern mode the timeline is not what plays, so it is not what is shown:
// the same rows become a rack (see setRack). Each row's band holds the
// pattern that generator is playing, repeated across the loop the mode plays,
// with the playhead going round it. The row labels, the add button and the
// zoom stay exactly where they were, so switching modes swaps what is to the
// right of the labels and nothing else.
class PlaylistComponent : public juce::Component,
                          public juce::FileDragAndDropTarget,
                          public KeepsPressesBack,
                          private FingerEditor,
                          private juce::ValueTree::Listener
{
public:
    // Two fingers tapped: undo; three: redo. The app's, which has more to do
    // for one than the history does (MainComponent::undoOrRedo).
    std::function<void()> onUndo, onRedo;

    // How wide the chevron at a pattern clip's corner is, or 0 for no chevron:
    // a finger's button on a touch screen, up to half of a clip that is narrow.
    static float menuButtonWidthFor (float clipWidth, bool forFinger);

    // For a test to say which finger is which (see TwoFingerScroll::identify).
    TwoFingerScroll& getTwoFingerScroll()  { return twoFingerScroll; }
    void pressWasLong() override  { twoFingerScroll.pressWasLong(); }

    // The length handle on the touch bar, dragged by so many pixels in all.
    void beginLengthGesture();
    void dragLengthBy (float pixels);
    void endLengthGesture();

    void invalidateWaveforms() { peakCache.clear(); repaint(); }

    enum class Tool
    {
        paint,
        select
    };

    explicit PlaylistComponent (juce::UndoManager& um);
    ~PlaylistComponent() override;

    std::function<void (const juce::String&)> onSelectGenerator;

    // A row label was double-clicked: the host should open that generator's
    // window (whichever tab it was last on).
    std::function<void (const juce::String&)> onOpenGenerator;

    // The "+ Generator" button in the tool strip; the host owns the add menu.
    // The rectangle is where to hang it (the button, in screen coords).
    std::function<void (juce::Rectangle<int>)> onAddGenerator;

    // Right-click on a row label: the generator's own menu (rename, delete),
    // with the label's screen area to hang it off.
    std::function<void (const juce::String& generatorId, juce::Rectangle<int>)> onGeneratorMenu;

    // A clip's pattern menu, Bounce Clip: the clip's stretch of the song,
    // its generator's track only, rendered and made a slicer of (toSlicer)
    // or kept as a file.
    std::function<void (const model::PlaylistClip&, bool toSlicer)> onBounceClip;

    // A click on the ruler asked for the transport to move to this beat (a
    // drag still sets the loop range; a right click clears it).
    std::function<void (double beat)> onSeek;

    // A clip was double-clicked: (generatorId, patternId) of the pattern the
    // host should open in the pattern editor.
    std::function<void (const juce::String&, const juce::String&)> onEditPattern;

    // A clip's dropdown picked a different pattern. The same selection a
    // double click makes, without opening a window: what the paint tool lays
    // down next on that row is the row's selected pattern, so choosing one
    // here is also choosing what comes next.
    std::function<void (const juce::String& generatorId,
                        const juce::String& patternId)> onSelectPattern;

    // Fired whenever the set of selected clips changes, with every selected
    // placement whatever its kind, in selection order. Sorting them out is
    // the host's panel's business: it shows one kind or another, and a
    // mixed selection is its call to make. Empty when nothing is selected.
    std::function<void (const std::vector<model::PlaylistItem>&)> onClipSelectionChanged;

    // An audio clip, or the label of a row with no instrument to open, was
    // double-clicked and is now what is selected: the host should have its
    // details pane out.
    std::function<void()> onShowDetails;

    // A picture clip double-clicked: the host opens what draws it (a
    // flipbook's editor), if anything does.
    std::function<void (const model::VisualClip&)> onEditVisualClip;

    // The paint tool on a video track's row: a new flipbook over that stretch
    // of it, which the host makes, places and opens.
    // (On a piano roll's, a spectrum's or a text's row, a clip of that.)
    std::function<void (const juce::String& generatorId, double startBeat, double lengthBeats)> onNewFlipbook;

    // The button on an audio track with nothing on it yet: the host picks the
    // file and puts it at the start of the song. The one way to an audio clip
    // where files cannot be dragged in (the iPad).
    std::function<void (const juce::String& generatorId)> onLoadBacking;

    // The button on the row of a singer with no voicebank, which nothing else
    // on the playlist tells from one that sings: the host opens the library
    // for it.
    std::function<void (const juce::String& generatorId)> onGetVoice;

    // The shortcuts that apply right now, for whichever help bar the host owns.
    // Only ours: the host appends its own global ones.
    std::function<void (std::vector<ShortcutHelpBar::Entry>)> onShortcutHelpChanged;

    // Cmd+V with nothing on the clipboard this playlist can paste, so the
    // host can say so rather than the key appearing to do nothing.
    std::function<void()> onNothingToPaste;

    // Something a finger did came to nothing, or what it is to do next: a
    // line for the host to show for a moment.
    std::function<void (const juce::String&)> onFingerNews;

    // How the menu of a held finger comes up; a test answers it itself.
    std::function<void (const juce::PopupMenu&, const juce::PopupMenu::Options&, std::function<void (int)>)> showFingerMenu = showMenuForThisPlatform;

    // Where the rows and the "+ Generator" band end: below it the viewport
    // shows nothing of this component, and the host's empty-state hint
    // (PlaylistEmptyHint.h) goes there.
    int getContentHeight() const  { return contentHeight(); }

    // One parameter an automation lane can drive: volume, pan, or a parameter
    // of the generator's instrument or one of its insert effects. Names and
    // ranges for the latter only exist in the live engine, which this
    // component deliberately has no access to -- hence the callback.
    struct AutomatableParamInfo
    {
        juce::String target;      // AutomationLane::volumeTarget / panTarget /
                                  // instrumentTarget, or an insert effect's id
        juce::String param;       // paramID; empty for volume and pan
        juce::String label;       // "Volume", "Cutoff (4OSC)", ...
        float minValue = 0.0f, maxValue = 1.0f, defaultValue = 0.0f;
        bool reversed = false;    // minValue at the lane's top, as its knob has it
    };

    // Asked whenever a lane needs the parameters a generator offers. Unset --
    // or answering nothing -- falls back to volume and pan, which every track
    // has regardless of what it hosts.
    std::function<std::vector<AutomatableParamInfo> (const juce::String& generatorId)> getAutomatableParams;

    void setSong (model::Song newSong);
    void setSelection (const juce::String& generatorId, const juce::String& patternId);

    // The first clip on a generator's row that plays something, alone
    // selected; false if there is none.
    bool selectFirstClipOf (const juce::String& generatorId);
    void setPlayheadBeats (double beats);

    // Once a display tick: the meters beside the rows' names.
    void updateMeters (const PeakSource& source);

    // Whether a press on a row's volume knob brings up a fader to move it by
    // (VolumeFaderPopup): on a touch screen, where the finger hides the knob.
    // A setting rather than only isTouchUi, so a test can have it anywhere.
    void setUsesVolumePopup (bool shouldUse)      { usesVolumePopup = shouldUse; }
    VolumeFaderPopup* getVolumePopup() const      { return volumePopup.get(); }

    // The column of the rows' names. Wider for a finger: the volume knob has
    // a square of its own beside the meter, and the name keeps its length.
    static constexpr int labelWidth = forTouch (120, 152);

    // A track's row: room for the notes under a clip's name.
    static constexpr int wideRowHeight = forTouch (50, 60);

    // For a phone (PhoneLayout.h), where that column is two fifths of the
    // screen: the name, mute and solo alone. The volume is in the details, and
    // the automation lanes stay shut; zooming is left to two fingers.
    void setCompact (bool);
    static constexpr int compactLabelWidth = 84;
    int labelColumnWidth() const  { return compact ? compactLabelWidth : labelWidth; }

    // While MIDI is recorded, a red dot on the row it goes to: the selected
    // one, if it plays patterns.
    void setRecording (bool isRecording)
    {
        if (std::exchange (recording, isRecording) != isRecording)
            repaint();
    }

    // While audio is recorded, a dot on the track's row and a red clip from
    // the beat the take began at to the playhead. No track: no take.
    struct Take
    {
        juce::String generatorId;
        std::optional<double> startBeat;   // none until the song runs
        bool operator== (const Take&) const = default;
    };
    void setTake (const Take& next)
    {
        if (take != next)
        {
            take = next;
            repaint();
        }
    }

    // After setPlayheadBeats, once a tick: scrolls to keep the playhead on
    // screen while `active` (playing, with following on).
    void followPlayhead (bool active);

    // Pattern mode's view: each generator's current pattern (by generator
    // id; a generator with none is absent), looping over loopBeats -- the
    // longest of them, which is how long the mode's loop is. Off, the
    // timeline comes back. The playhead is then a beat into the loop, which
    // is what the transport reports in Pattern mode anyway.
    void setRack (bool shouldShowRack, std::map<juce::String, juce::String> currentPatterns, double loopBeats);
    bool isShowingRack() const  { return rackMode; }

    // Room left at the toolbar's start for what the host lays over it (the
    // transport strip): the toolbar's own buttons begin after it.
    void setToolbarInset (int inset)
    {
        if (inset != toolbarInset)
        {
            toolbarInset = inset;
            layOutToolStrip();
            repaint();
        }
    }

    // A control of the host's at the head of the toolbar, before the tools, at
    // the size it has: Pattern / Song, on a touch screen. Not owned.
    void setToolbarLead (juce::Component& lead)
    {
        toolbarLead = &lead;
        addAndMakeVisible (lead);
        layOutToolStrip();
    }

    // The ruler, tall enough to press for a seek: a finger's height on a
    // touch screen.
    static constexpr int tallRulerHeight = forTouch (26, touchTarget::minimum);

    // The band over the rows: the tools, the tempo lane, the ruler. The rows
    // start under it, in Song mode where the window is not short this far down.
    static constexpr int fullHeaderHeight = toolStrip::height + 20 + tallRulerHeight;
    int headerHeight() const  { return toolbarHeight + laneHeight() + rulerHeight(); }

    // Called by the host when the viewport we sit in changes size. Our width
    // is clamped to at least the viewport's, so the header band spans the
    // window -- but nothing else tells us the viewport grew.
    void hostViewportResized()
    {
        if (auto* viewport = getViewport())
            if (const bool isShort = viewport->getHeight() < leastHeightForTallRuler(); isShort != shortRuler)
            {
                closeVolumePopup();   // the rows move
                shortRuler = isShort;
                repaint();
            }

        if (rackMode)
            fitRackToView();

        updateSize();
    }

    void setTool (Tool newTool);
    Tool getTool() const  { return tool; }

    // The touch build's switch in the tools' place: with it on, one finger
    // dragged lays the pattern down along the way, as the paint tool does
    // under a mouse; with it off it moves the view (FingerEdit.h).
    void setDrawsAlongDrags (bool shouldDraw);
    bool drawsAlongDrags() const override  { return drawsAlong; }

    // Modifier keys held down for every press, from the touch build's eraser
    // toggle (see TouchUi.h's withModifiers).
    void setTouchModifiers (juce::ModifierKeys mods)  { touchModifiers = mods; }

    // Holding shift is the select tool for as long as it is held, whatever the
    // toolbar says (see SelectionModifiers.h). Every gesture that asks "which
    // tool is this?" asks this instead, and so does the help bar.
    Tool getEffectiveTool (const juce::ModifierKeys& mods) const
    {
        // A finger's gesture says for itself which of the two it is.
        if (fingerDoes != Does::nothing)
            return fingerDoes == Does::band ? Tool::select : Tool::paint;

        return selection::isSelectToolOverride (mods) ? Tool::select : tool;
    }

    // ⇧ with the paint tool up starts a rubber band wherever the pointer is,
    // clips included, where the select tool itself would grab the clip. ⇧ is
    // what stands in for the select tool while painting, and a painted section
    // is a wall of clips with no empty bar to start a band from, so the band
    // has to be able to start on one. ⌘ still wins: ⌘-drag from a clip is the
    // duplicate, whichever tool is up.
    bool bandStartsOnClips (const juce::ModifierKeys& mods) const
    {
        return tool == Tool::paint && selection::isSelectToolOverride (mods)
                && ! selection::isDuplicateModifier (mods);
    }

    void paint (juce::Graphics&) override;
    void resized() override;
    void moved() override;

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scaleFactor) override;
    void modifierKeysChanged (const juce::ModifierKeys&) override;
    bool keyPressed (const juce::KeyPress&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const juce::StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    // A phone's row holds a finger's switches under the name rather than beside
    // it, the column being narrow; elsewhere the rows on screen matter more.
    static constexpr int compactRowHeight = 76;
    // compact is a phone's layout wherever it is built, a test on the Mac too.
    bool isForFinger() const  { return compact || isTouchUi; }
    int rowHeight() const  { return compact ? compactRowHeight : wideRowHeight; }

    // The band under the last row, which holds the "+ Generator" button.
    static constexpr int addRowHeight = 38;
    // Band above the rows: a strip of controls, the tempo lane, then the bar
    // ruler. All three are pinned to the top of the visible area, so the rows
    // start below the set of them.
    //
    // The lane is its own strip rather than an overlay on the ruler: the ruler
    // is already a drag target for the loop range, and a marker sitting in it
    // would mean every ruler press had to decide which of the two it meant.
    static constexpr int toolbarHeight = toolStrip::height;
    static constexpr int markerLaneHeight = 20;
    // Pattern mode has no markers to show, so no lane for them.
    int laneHeight() const    { return rackMode ? 0 : markerLaneHeight; }

    // Where the window leaves the rows less than three of them -- the iPad's
    // on-screen keyboard up, a small window -- they get the ruler's extra back.
    static constexpr int shortRulerHeight = forTouch (20, 28);
    static_assert (fullHeaderHeight == toolbarHeight + markerLaneHeight + tallRulerHeight);
    int leastHeightForTallRuler() const  { return fullHeaderHeight + 3 * rowHeight() + addRowHeight; }
    bool shortRuler = false;
    int rulerHeight() const  { return shortRuler ? shortRulerHeight : tallRulerHeight; }

    // Zoom limits, in pixels per beat. The bottom of the range is where a
    // 4-beat bar is still ~12px wide, which is about as far out as the grid
    // stays meaningful; the top is roughly one bar per screenful of a clip.
    static constexpr double defaultPixelsPerBeat = 14.0;
    static constexpr double minPixelsPerBeat = 3.0;
    static constexpr double maxPixelsPerBeat = 64.0;

    // The pattern chevron in a clip's top-right corner, and its inset from the
    // clip's edge.
    static constexpr float menuButtonWidth = 15.0f;
    static constexpr float menuButtonInset = 3.0f;
    static constexpr float menuButtonFingerHeight = 36.0f;

    // The grip on a clip's right edge that resizes it. Narrow, because it
    // sits inside the clip and everything to its left still drags the clip.
    static constexpr float trimHandleWidth = 6.0f;

    // The automation lane an expanded row carries under its clip band, and the
    // points on its curve. The hit radius is larger than the drawn dot, or
    // grabbing one would take pixel aim; the segment distance is how close to
    // the line a double click has to land to split it.
    static constexpr int automationLaneHeight = 40;
    static constexpr float autoPointRadius = 3.5f;
    static constexpr float autoPointHitRadius = 6.0f;
    static constexpr float autoSegmentHitDistance = 5.0f;
    static constexpr float autoLaneValuePad = 4.0f;   // top/bottom inset of the value range

    // Beats are doubles, so every "is this the same bar / does this overlap"
    // test needs a little slack.
    static constexpr double beatTolerance = 1.0e-9;

    // What a press goes on to do while the button is held, one struct per kind
    // of drag holding only what that drag needs to remember, so none of it
    // outlives the drag or can be read by another (`drag` below; the press,
    // move and release of each live in PlaylistDrags.cpp).

    // The paint tool laying the row's pattern into each empty slot it
    // crosses, and the erase gesture taking away each clip it crosses.
    struct PaintDrag {};
    struct EraseDrag {};

    // The paint tool on a video track's row: the stretch a new flipbook will
    // cover, from the bar of the press -- a bar for a click, or as far as it
    // is dragged -- never over a clip already there.
    struct FlipbookDrag
    {
        int row = -1;
        double anchor = 0.0;
        bool dragged = false;   // the pointer has travelled: the range follows it
    };

    // The selection carried along by the clip that was grabbed.
    struct MoveDrag
    {
        double grabOffsetBeats = 0.0;     // where in the grabbed clip the pointer went down
        double anchorOriginStart = 0.0;   // that clip's start when the drag began
        double lastStart = 0.0;           // last start we wrote, so a drag only writes on a change
        std::vector<double> originStarts; // parallel to selectedClips

        // Whether the move is of audio and picture clips alone, which follow
        // the fine grid; anything with a pattern clip in it keeps to bars.
        bool fine = false;

        // ⌘ went down on a clip that was already selected. Which gesture that
        // is depends on what happens next: a drag copies the selection and
        // moves it, a click without one takes the clip out of the selection.
        // So it is held here until the mouse says which.
        juce::ValueTree pendingToggle;

        // The copies a duplicate drag has put down at the selection's origin,
        // so that letting go of ⌘ before the mouse can take them back again.
        std::vector<juce::ValueTree> originCopies;
    };

    // A clip's right edge: the clip whose edge was grabbed, every clip the
    // drag writes to (the selected clips of its kind when the grabbed one is
    // selected, otherwise just that clip), and the end we last wrote, so
    // dragging within the same beat writes nothing.
    struct TrimDrag
    {
        juce::ValueTree clip;
        std::vector<juce::ValueTree> targets;
        double lastEnd = 0.0;
        double grabOffsetBeats = 0.0;
    };

    // A pattern clip's right edge without ⌘: the pattern itself. The clips
    // that follow the pattern are fixed when the drag starts so they do not
    // change as lengths do during it.
    struct PatternLengthDrag
    {
        juce::ValueTree clip;
        std::vector<juce::ValueTree> followers;
        double lastEnd = 0.0;

        // A finger's, on the grip or the bar's handle: the clips that have no
        // room to follow stay as long as they were, where the mouse's drag is
        // refused for them. A Pattern laid end to end -- which is what
        // painting makes -- could otherwise not be made longer by any of its
        // clips, and a finger has no ⌘ to resize one alone with.
        std::optional<double> cutsOthersAt {};   // the pattern's length at the press
        double grabOffsetBeats = 0.0;            // how far past the edge a finger has the grip
    };

    // The ruler: the end of the loop range that stays put, plus whether the
    // pointer ever left the bar it went down in (a click without a drag seeks
    // instead) and the bar the press itself landed on, which is where the
    // seek goes -- the anchor may be the far loop edge when the press grabbed
    // the near one.
    struct LoopDrag
    {
        double anchorBeats = 0.0;
        double pressBeats = 0.0;
        bool moved = false;
    };

    // A tempo or time signature change on the lane above the ruler: the change
    // being moved, where in it the pointer went down, and the beat we last
    // wrote so dragging within one beat writes nothing.
    struct MarkerDrag
    {
        juce::ValueTree marker;
        double grabOffsetBeats = 0.0;
        double lastBeat = 0.0;
    };

    // A point on a row's automation lane: the PT being moved, the lane's
    // parameter and row as they were at the press, and the last beat/value
    // written so dragging within one beat writes nothing.
    struct AutoPointDrag
    {
        juce::ValueTree point;
        AutomatableParamInfo info;
        int row = -1;
        double lastBeat = 0.0;
        float lastValue = 0.0f;
    };

    // The select tool on empty space, or ⇧ anywhere with the paint tool: the
    // band, the corner it grows from, and the selection it started from so ⌘
    // adds to it.
    struct RubberBandDrag
    {
        juce::Rectangle<float> band;
        juce::Point<float> anchor;
        std::vector<juce::ValueTree> baseSelection;

        // ⇧ went down on a clip with the paint tool up: a drag is the band,
        // a click without one adds the clip to the selection or takes it out.
        juce::ValueTree pendingToggle;
    };

    // A row's label, up or down: its place in the generator order. The row
    // being dragged, the gap it would drop into (-1 until the pointer has
    // moved far enough to mean it), and the pointer.
    struct RowDrag
    {
        juce::String generatorId;
        int gap = -1;
        float y = 0.0f;
    };

    // The volume knob under a row's name, up or down. Where on the fader's
    // travel it is, kept here rather than read back from the song so that the
    // steps of a slow drag add up; and whether the pointer has gone far enough
    // to mean it.
    struct VolumeDrag
    {
        juce::String generatorId;
        float travel = 0.0f;
        float lastY = 0.0f;
        bool moved = false;

        // Taken hold of again with its fader already up: the same undo step
        // goes on, so taking this press back is by value, not by undoing.
        std::optional<float> dbToGoBackTo;
    };

    using Drag = std::variant<std::monostate, PaintDrag, EraseDrag, FlipbookDrag, MoveDrag, TrimDrag,
                              PatternLengthDrag, LoopDrag, MarkerDrag, AutoPointDrag, RubberBandDrag, RowDrag, VolumeDrag>;

    // The drag under way, when it is one of this kind; null otherwise.
    template <typename Kind> Kind* dragAs()              { return std::get_if<Kind> (&drag); }
    template <typename Kind> const Kind* dragAs() const  { return std::get_if<Kind> (&drag); }
    bool isDragging() const  { return ! std::holds_alternative<std::monostate> (drag); }

    // What a move of the pointer does to each kind of drag, with the button
    // held (see mouseDrag).
    void continueDrag (std::monostate&, const juce::MouseEvent&)  {}
    void continueDrag (PaintDrag&, const juce::MouseEvent&);
    void continueDrag (EraseDrag&, const juce::MouseEvent&);
    void continueDrag (FlipbookDrag&, const juce::MouseEvent&);
    void continueDrag (MoveDrag&, const juce::MouseEvent&);
    void continueDrag (TrimDrag&, const juce::MouseEvent&);
    void continueDrag (PatternLengthDrag&, const juce::MouseEvent&);
    void continueDrag (LoopDrag&, const juce::MouseEvent&);
    void continueDrag (VolumeDrag&, const juce::MouseEvent&)  {}   // both modes: see dragVolumeTo
    void continueDrag (MarkerDrag&, const juce::MouseEvent&);
    void continueDrag (AutoPointDrag&, const juce::MouseEvent&);
    void continueDrag (RubberBandDrag&, const juce::MouseEvent&);
    void continueDrag (RowDrag&, const juce::MouseEvent&)  {}   // before the rack's early return; see mouseDrag

    // The row under a paint or erase drag, or -1 when the pointer is off the
    // grid: over the labels, the header, or no row.
    int gridRowUnder (juce::Point<float>) const;

    // One tempo or time signature change as the lane draws and hit-tests it.
    // Both kinds differ only in what they say and where they may land, so the
    // lane holds them in one list rather than branching everywhere.
    struct Marker
    {
        juce::ValueTree state;
        double beat = 0.0;
        juce::String text;
        juce::Rectangle<float> bounds;

        bool isTempo() const  { return state.hasType (model::ids::TEMPO); }
    };

    // A placement on the grid, whichever node type it is. The two kinds differ
    // in almost everything they draw and almost nothing about how they are
    // hit-tested, selected, moved or deleted, so all of that goes through this
    // rather than branching on the type in a dozen places.
    struct Placement
    {
        juce::ValueTree state;
        double start = 0.0;
        double length = 0.0;

        bool isAudio() const    { return state.hasType (model::ids::AUDIOCLIP); }
        bool isVisual() const   { return state.hasType (model::ids::VISUALCLIP); }
        bool isPattern() const  { return state.hasType (model::ids::CLIP); }
        double getEnd() const  { return start + length; }
    };

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { refresh(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override              { refresh(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override       { refresh(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override               { refresh(); }
    void valueTreeParentChanged (juce::ValueTree&) override                             {}

    void refresh();
    void updateSize();
    void layOutToolStrip();
    void layOutMeters();

    // The pinned label column's ground, and a row's cell on it: painted there
    // and by the meters over it.
    juce::Colour labelGroundColour() const  { return juce::Colour (rackMode ? 0xff1f1f23 : 0xff232327); }
    juce::Colour labelCellColour (const model::Generator& generator) const
    {
        return juce::Colour (generator.getId() == selectedGeneratorId ? 0xff35353d : 0xff2b2b30);
    }
    double getContentLengthBeats() const;

    // The one funnel between beats and pixels: zoom only has to change
    // pixelsPerBeat for the grid, the clips, the ruler and every hit test to
    // follow.
    float beatToX (double beat) const  { return (float) ((double) labelColumnWidth() + beat * pixelsPerBeat); }
    double xToBeat (float x) const     { return ((double) x - (double) labelColumnWidth()) / pixelsPerBeat; }

    // Rows are no longer all one height: an expanded row carries its
    // automation lane under its clip band, pushing everything below it down.
    // Everything that maps y to a row has to say which band it means, so the
    // clip gestures and the lane gestures cannot claim each other's pixels.
    int contentHeight() const;   // the header, the rows and the "+ Generator" band
    int rowTotalHeight (int row) const;
    float rowY (int row) const;    // top of the row's clip band
    int rowAt (float y) const;     // clip band or lane; numRows below the last row, -1 above
    int clipRowAt (float y) const; // like rowAt, but -1 when y is in an automation lane
    int laneRowAt (float y) const; // -1 unless y is in an automation lane

    // Bars, all of them from the model, so a section in another time signature
    // has bars of its length everywhere at once. snapToBar is what painting and
    // a file drop land on; nearestBar is for the gestures that have to follow
    // the pointer in both directions, a clip move among them.
    double snapToBar (double beat) const;

    // The finer grid picture clips live on: a beat, half of one or a
    // sixteenth, whichever the zoom leaves room to aim at. Pictures are cut
    // to the music far more finely than patterns are arranged, and a bar
    // grid made a picture clip impossible to place where the cut belongs.
    double fineStep() const;
    double snapFine (double beat) const;
    double nearestFine (double beat) const;

    // Where an audio or picture clip, or an automation point, lands: the fine
    // grid, or exactly where the pointer is while the snap override (Alt,
    // SelectionModifiers.h) is held. Pattern clips never come here: they are
    // laid out in bars, and a pattern off the bar line is a mistake rather
    // than a placement.
    double nearestFree (double beat, const juce::ModifierKeys&) const;
    static bool snapsToBars (const juce::ValueTree& clip)  { return clip.hasType (model::ids::CLIP); }

    // How long a click of the paint tool on this row would make a clip, or
    // nothing when it makes none: the pattern's length on a pattern row, a
    // bar (of new flipbook) on a video track's row.
    std::optional<double> paintLengthForRow (const model::Generator&) const;

    // A video track's row has no pattern to paint: the paint tool marks out
    // a stretch for a new flipbook instead -- a bar for a click, or as far as
    // it is dragged -- never over a clip already there.
    // `dragged` once the pointer has travelled: until then the range is the
    // click's bar.
    std::pair<double, double> flipbookRange (const model::Generator&, double anchorBeat, double beat,
                                             bool dragged) const;
    void askForFlipbook (const model::Generator&, std::pair<double, double> range);   // onNewFlipbook, if there is room
    double snapForRow (const model::Generator&, double beat) const;
    double nextBarAfter (double beat) const;
    double barLengthAt (double beat) const;

    // The nearest bar line, optionally as it would be without one time
    // signature change in the song. Where such a change may land is decided by
    // every *other* change, never by itself: bar lines it defines move with it,
    // and snapping to those would let a drag leave it off the grid entirely.
    double nearestBar (double beat, const juce::ValueTree& ignore = {}) const;

    // Every bar line from the start of the song up to untilBeat, as
    // (0-based bar, its start, its length). The one walk over the time
    // signature changes that the ruler and the grid both draw from.
    void forEachBar (double untilBeat, const std::function<void (int, double, double)>&) const;

    // The shortest bar anywhere in the song, which is what the ruler and the
    // grid thin their lines against: a step that keeps 3/4 bars apart keeps
    // the 4/4 ones apart too.
    double shortestBar() const;

    juce::Viewport* getViewport() const;

    RowMeters rowMeters;
    bool recording = false;
    Take take;

    // Two fingers scroll (see TouchUi.h); the gesture the first finger began
    // is taken back when the second arrives.
    TwoFingerScroll twoFingerScroll;
    bool startsDrawing (const juce::MouseEvent&) const;   // see TwoFingerScroll

    std::optional<Place> fingerIsOn (const juce::MouseEvent&) const override;
    void fingerCameDown() override  { closeVolumePopup(); }
    void setFingerDoes (Does) override;
    void fingerHeld (const juce::MouseEvent&) override;
    void fingerHoldTakenBack() override;
    Edges edgesFor (Does) const override;
    void fingerMenu (const juce::MouseEvent&) override;
    void beginRubberBand (const juce::MouseEvent&);
    void showClipMenu (juce::Rectangle<int> screenArea);
    void showGridMenu (int row, double beat, juce::Rectangle<int> screenArea);
    void tellFinger (const juce::String& news) const  { if (onFingerNews) onFingerNews (news); }

    // What the mouse calls under way are, when they are a finger's.
    Does fingerDoes = Does::nothing;
    bool drawsAlong = false;

    // The clips a finger has just put down, while they are what is selected: a
    // tap on empty grid puts down the next then, where with anything else
    // selected it only lets go.
    std::vector<juce::ValueTree> justPlaced;

    // While a finger is held: what was selected before, and the empty bar it
    // is on, outlined.
    std::optional<std::vector<juce::ValueTree>> selectionBeforeHold;
    juce::Rectangle<float> heldBar;
    juce::ModifierKeys touchModifiers;
    void cancelGesture (const juce::MouseEvent&);
    std::vector<juce::ValueTree> selectionAtPress;   // for it to put back

    // Esc during a drag: whatever it did so far is taken back, and the rest of
    // the drag does nothing. False when no drag was under way.
    bool cancelDrag();

    // The arrow keys: the selected clips a bar later (direction 1) or earlier
    // (-1), all or nothing as a drag is. Presses in quick succession are one
    // step of undo (NudgeTransactions.h).
    bool nudgeSelection (int direction);
    NudgeTransactions nudgeTransactions { "Nudge clips" };

    void selectAllClips();

    // The touch build's bar under the selected clips (see ActionBar.h), and
    // what its buttons do. Null on the desktop.
    std::unique_ptr<ClipActionBar> clipBar;

    // And in Pattern mode, the bar under the row last tapped (rackBarGeneratorId,
    // empty while it is put away), that opens the pattern the row plays.
    std::unique_ptr<PatternActionBar> rackBar;
    juce::String rackBarGeneratorId;
    void updateRackBar();
    void openRackBarPattern();

    // Puts a touch bar under `target`, or over it when there is no room
    // below, inside what is on screen below the header.
    void placeActionBar (juce::Component& bar, juce::Rectangle<float> target, int width, int height);

    void updateClipBar();

    // The selected clip that ends last, whose grip a touch screen shows.
    std::optional<juce::Rectangle<float>> fingerGripClip (juce::ValueTree* itself = nullptr) const;
    int rowOf (const juce::ValueTree& clip) const;   // -1 for none

    // The clip a finger at this point means by a tap, and the place a drag or
    // a long press there is on: what is selected reaches further than it is
    // drawn (FingerReach.h).
    juce::ValueTree clipUnderFinger (juce::Point<float>) const;
    Place placeUnderFinger (juce::Point<float>) const;
    juce::ValueTree clipToHold (juce::Point<float>) const;
    juce::Rectangle<float> selectionBounds() const;   // empty when nothing is selected
    void openSelectedClip();

    // The length handle's drag (touch build). Not one of `drag`'s: it is a
    // finger on the bar, not a press on the grid, and the grid's gestures
    // carry on around it. A pattern clip's handle resizes the pattern, any
    // other clip's resizes the clips of its kind.
    struct LengthGesture
    {
        double end = 0.0;   // where the grabbed clip ended when the handle came down
        std::variant<TrimDrag, PatternLengthDrag> edge;
    };

    std::optional<LengthGesture> lengthGesture;
    void beginDuplicateDrag();
    void dragDuplicateBy (float pixels);
    void endDuplicateDrag();
    void setPixelsPerBeat (double newPixelsPerBeat, float anchorX);
    void zoomBy (double factor);

    // Top-left of the part of us the viewport is showing, in our own
    // coordinates. A scrolled Viewport moves its content to a negative
    // position, so this pins the header band on screen while the grid scrolls.
    juce::Point<int> visibleOrigin() const  { return { std::max (0, -getX()), std::max (0, -getY()) }; }

    // Where the pinned band actually sits. Everything that hit-tests the grid
    // has to exclude this, not just the reserved strip at the very top.
    juce::Rectangle<float> headerBounds() const
    {
        return { 0.0f, (float) visibleOrigin().y, (float) getWidth(), (float) headerHeight() };
    }

    // The row-label column is pinned to the left edge of the visible area the
    // same way the header band is pinned to its top, so scrolling right never
    // takes the row names off screen. Everything that used to test against
    // labelWidth tests against this edge instead.
    float labelBandLeft() const   { return (float) visibleOrigin().x; }
    float labelBandRight() const  { return labelBandLeft() + (float) labelColumnWidth(); }
    bool inLabelBand (juce::Point<float> p) const  { return p.x < labelBandRight(); }

    juce::Rectangle<float> toolbarBounds() const  { return headerBounds().withHeight ((float) toolbarHeight); }

    // The marker lane and the ruler are time, so they start where the rows'
    // lanes start: right of the pinned labels. Above the labels is the header's
    // corner, which nothing scrolls under and no gesture of theirs reaches.
    juce::Rectangle<float> markerLaneBounds() const
    {
        return headerBounds().withTrimmedTop ((float) toolbarHeight).withHeight ((float) laneHeight())
                             .withLeft (labelBandRight());
    }

    juce::Rectangle<float> rulerBounds() const
    {
        return headerBounds().withTrimmedTop ((float) (toolbarHeight + laneHeight())).withLeft (labelBandRight());
    }

    juce::Rectangle<float> headerCornerBounds() const
    {
        return headerBounds().withTrimmedTop ((float) toolbarHeight).withLeft (labelBandLeft())
                             .withWidth ((float) labelColumnWidth());
    }

    std::optional<model::Pattern> patternForRow (const model::Generator&) const;

    // Resolves a playlist node into a Placement. Everything that draws,
    // hit-tests, moves or measures a clip has to go through this, or a clip
    // whose length isn't its pattern's ends up drawn in one place and clicked
    // in another. Empty when the clip's generator, or the pattern it names,
    // has gone.
    std::optional<Placement> placementFor (const juce::ValueTree&) const;
    std::vector<Placement> placementsFor (const model::Generator&) const;
    std::optional<Placement> placementAt (const model::Generator&, double beat) const;

    juce::Rectangle<float> slotBounds (int row, double startBeats, double lengthBeats) const;
    std::optional<juce::Rectangle<float>> boundsForClip (int row, const juce::ValueTree&) const;
    bool isRangeFree (const model::Generator&, double startBeats, double lengthBeats,
                      bool ignoreSelectedClips = false,
                      const juce::ValueTree& alsoIgnore = {}) const;

    // The one handle a pattern clip carries, given the clip's painted bounds,
    // and the one an audio clip carries instead. Both are empty when the clip
    // is too narrow to hold them.
    juce::Rectangle<float> patternMenuBounds (juce::Rectangle<float> clipRect) const;
    juce::Rectangle<float> trimHandleBounds (juce::Rectangle<float> clipRect) const;

    // The clip painted, or an invalid tree when the slot was not free.
    juce::ValueTree paintClip (int row, double beat);
    bool eraseClip (int row, double beat);

    // Gives every clip the trim drag is touching the same length in beats,
    // each one refused on its own if it would run into a neighbour.
    void trimSelectionTo (TrimDrag&, double targetEnd);

    // The pattern-length drag: the pattern the grabbed clip plays becomes as
    // long as targetEnd is from that clip's start. All or nothing: if any
    // follower would run into a neighbour, nothing changes.
    void dragPatternLengthTo (PatternLengthDrag&, double targetEnd);
    void paintPatternLengthHint (juce::Graphics&, const PatternLengthDrag&) const;

    // The clips that should keep playing a pattern whole when its length
    // changes: those with no length of their own, and those whose own length
    // is the pattern's current one. Everything else was cut or extended on
    // purpose, and keeps that length.
    std::vector<juce::ValueTree> patternLengthFollowers (const model::Generator&,
                                                         const model::Pattern&) const;

    // Sets the pattern's length and has every follower inherit it again. False,
    // and nothing written, when a follower at that length would overlap.
    bool resizePattern (const model::Generator&, model::Pattern, double lengthBeats,
                        const std::vector<juce::ValueTree>& followers);

    // The followers that would, at that length, are kept at the one they have
    // at `oldLength`; the rest are returned.
    std::vector<juce::ValueTree> cutFollowersWithoutRoom (const model::Generator&, const PatternLengthDrag&, double newLength);

    // Once for each drag that sets a length by finger: why it goes no further.
    void tellIfBlocked (const juce::ValueTree& clip, double wantedEnd);
    bool toldBlocked = false;

    // The three writes that have to know which kind of placement they are
    // holding, so that nothing else does. copyPlacement puts the same clip
    // (same pattern or file slice, same length and offset) down at start.
    void removePlacement (const juce::ValueTree&);
    void setPlacementStart (const juce::ValueTree&, double startBeats);
    juce::ValueTree copyPlacement (const juce::ValueTree&, double startBeats);
    void duplicateSelection();
    void deleteSelection();

    // Moves the selection so the grabbed clip starts at targetStart, keeping
    // the set's shape. The modifiers say whether this is a duplicate drag; see
    // syncDragDuplicate, which the callers that are a drag go on to when this
    // has moved anything (true).
    bool dragSelectionTo (MoveDrag&, double targetStart, const juce::ModifierKeys& mods);

    // The modifier pressed part way through a move (or held from the press):
    // the clips being dragged carry on, and copies are put down where they
    // started, so the result is the same as having held it from the press.
    // Released again before the mouse goes up, those copies are taken back.
    // Clips never stack, so the copies only go down once the selection has
    // left its origin slots -- and until they have, dragSelectionTo refuses
    // any move that would keep overlapping them, so a ⌘-drag can never end as
    // a plain move by accident.
    void syncDragDuplicate (MoveDrag&, const juce::ModifierKeys& mods);

    // The clipboard. It goes through the app clipboard (AppClipboard.h) as XML rather than
    // through a member of ours, so a copy made here survives being pasted from
    // another window -- and so nothing has to be told when the song is
    // replaced. Anything on the clipboard that is not ours reads as nothing.
    void copySelection();
    void cutSelection();
    void pasteClips();

    // The selected placements as one XML payload, each with its start relative
    // to the earliest of them: the payload says the shape of the group and the
    // paste says where it goes. Invalid when nothing is selected.
    juce::ValueTree makeClipboardPayload() const;
    static juce::ValueTree readClipboardPayload();

    // Where a paste lands: the bar under the pointer while it is over a row,
    // and the bar the playhead sits in otherwise -- so it follows the mouse
    // when there is one to follow and the transport when there isn't.
    double pasteTargetBeat() const;

    // The row and bar a paste asked for by finger goes to: it hovers nowhere.
    std::optional<std::pair<int, double>> pasteAt;

    // The generator a clipboard entry belongs to: by id, or -- for a paste into
    // a song that no longer holds that id -- by the name it was copied under.
    std::optional<model::Generator> generatorForClipboardEntry (const juce::ValueTree&) const;

    // The row under the pointer, when a paste of these clips should go there
    // rather than back to the row they came from; see the .cpp.
    std::optional<model::Generator> rowForPastedMedia (const juce::ValueTree& payload) const;

    void showPatternMenu (const model::PlaylistClip&, juce::Rectangle<float> buttonBounds);

    // The New and Clone items of that menu: a fresh pattern (empty, or a copy
    // of the one the clip plays now) on the clip's own generator, which the
    // clip then plays. One undo step covers making it and switching to it.
    void makePatternForClip (juce::ValueTree clipState, bool clone);

    // The Split items of that menu: the clip cut at the bar line nearest the
    // playhead, or every `everyBars` bars from its first bar line (0 for the
    // playhead). Pieces cut every few bars that play the same notes are folded
    // into one pattern, which is what turns a long imported part back into
    // its loops. One undo step; the pieces are left selected.
    void splitClip (juce::ValueTree clipState, int everyBars);

    // The bar lines a clip from `start` to `end` is cut at, every `everyBars`.
    std::vector<double> splitCuts (double start, double end, int everyBars) const;
    static constexpr std::array<int, 4> splitBarChoices { 1, 2, 4, 8 };

    void dragLoopTo (LoopDrag&, double beat);
    void updateRubberBand (RubberBandDrag&, juce::Point<float> position);

    // The tempo lane. Markers are rebuilt from the model on demand rather than
    // cached: there are a handful of them, and a cache would be one more thing
    // an undo could leave pointing at a change that has gone.
    std::vector<Marker> markers() const;
    std::optional<Marker> markerAt (juce::Point<float> position) const;
    juce::String openingText() const;                // "120 4/4", empty when a change is there instead
    juce::Rectangle<float> openingBounds() const;

    // Whether a change of the same kind already sits on this beat, ignoring
    // one tree (the marker being dragged). Two changes on the same beat would
    // fight over which one wins, so nothing is allowed to make a pair.
    bool hasChangeAt (bool tempo, double beat, const juce::ValueTree& ignore = {}) const;

    void addTempoChangeAt (double beat, double bpm);
    void addTimeSigChangeAt (double beat, model::TimeSignature);
    void removeMarker (const juce::ValueTree&);
    void dragMarkerTo (MarkerDrag&, double beat);

    // Asks for a value, then writes it. Editing an existing change passes its
    // tree; adding one passes an empty tree and the beat it would go on, so a
    // cancelled dialog leaves nothing behind.
    void editTempoValue (juce::ValueTree existing, double beatForNew);
    void chooseTimeSigValue (juce::ValueTree existing, double beatForNew,
                             juce::Rectangle<float> targetArea);
    void showMarkerMenu (const Marker&);
    void showLaneMenu (double beat, juce::Point<float> position);

    // The automation lane under an expanded row. Which rows are expanded and
    // which parameter each lane shows are UI state like the selection; the
    // AUTOCURVE itself is only made once a point lands on it, so browsing
    // parameters leaves the song alone.
    bool isGeneratorExpanded (const juce::String& generatorId) const;
    bool isRowExpanded (int row) const;
    void toggleRowExpanded (int row);

    juce::Rectangle<float> disclosureBounds (int row) const;
    juce::Rectangle<float> disclosureTarget (int row) const;   // what takes the press

    // The switches under a row's name: mute and solo, the mixer's own (the
    // two are the same values), or on a reference track solo -- which plays
    // it instead of the mix -- and Match, its loudness matched to the mix.
    enum class RowSwitch { none, mute, solo, match };
    std::vector<std::pair<RowSwitch, juce::Rectangle<float>>> rowSwitches (int row) const;
    RowSwitch rowSwitchAt (int row, juce::Point<float>) const;
    void toggleRowSwitch (int row, RowSwitch);

    // Beside them, the track's volume: the mixer's fader as a small knob.
    // Empty for a row that makes no sound. What takes the press is larger
    // than what is drawn, and for a finger most of the space there is: the
    // cell itself stays as it is.
    juce::Rectangle<float> volumeKnobBounds (int row) const;
    juce::Rectangle<float> volumeKnobTouchTarget (int row) const;
    int volumeKnobAt (juce::Point<float>) const;   // the row, or -1
    bool beginVolumeDrag (const juce::MouseEvent&);
    void dragVolumeTo (VolumeDrag&, const juce::MouseEvent&);
    void endVolumeDrag (const juce::MouseEvent&);
    void takeBackVolumeDrag();
    void paintVolumeKnob (juce::Graphics&, int row, const model::Generator&);

    // The fader over the window. Everything done from when it comes up to
    // when it goes is one undo step.
    void showVolumePopup (const model::Generator&, int row);
    void closeVolumePopup();
    bool isVolumePopupFor (int row) const;
    bool usesVolumePopup = isTouchUi;
    bool compact = false;   // see setCompact
    std::unique_ptr<VolumeFaderPopup> volumePopup;
    void paintVolumeReadout (juce::Graphics&);
    juce::Rectangle<float> automationLaneBounds (int row) const;   // empty when collapsed
    juce::Rectangle<float> automationCurveBounds (int row) const;  // the part right of the labels
    juce::Rectangle<float> laneSelectorBounds (int row) const;

    std::vector<AutomatableParamInfo> automatableParamsFor (const juce::String& generatorId) const;
    AutomatableParamInfo displayedParamFor (const juce::String& generatorId) const;
    std::optional<model::AutomationLane> displayedLaneFor (const model::Generator&) const;

    // Values map linearly between the parameter's own min and max, so the lane
    // never has to know what the number means.
    float valueToLaneY (float value, const AutomatableParamInfo&, juce::Rectangle<float> curveArea) const;
    float laneYToValue (float y, const AutomatableParamInfo&, juce::Rectangle<float> curveArea) const;

    std::optional<model::AutomationPoint> autoPointAt (int row, juce::Point<float> position) const;
    bool isNearCurveSegment (int row, juce::Point<float> position) const;

    // The curve's value at a beat. Segments are straight lines here -- the
    // model's bend value is deliberately ignored this pass -- and the curve is
    // flat before the first point and after the last, which is also how the
    // engine plays it.
    static float curveValueAtBeat (const std::vector<model::AutomationPoint>&, double beat);

    void showLaneParamMenu (int row);
    void paintAutomationLane (juce::Graphics&, int row, const model::Generator&, juce::Colour rowColour);
    void dragAutoPointTo (AutoPointDrag&, juce::Point<float> position, const juce::ModifierKeys&);

    bool isSelected (const juce::ValueTree& clip) const;
    void selectClip (const juce::ValueTree&, bool extend);
    void addToSelection (const juce::ValueTree&);
    void clearSelection();
    void openTrack (const model::Generator&);   // its label double-clicked
    void pruneSelection();

    // The single funnel for "the selection may have moved": repaints and tells
    // the host, but only when the set actually differs from what it last heard.
    void selectionChanged();
    void updateShortcutHelp();

    void paintMarkerLane (juce::Graphics&);

    // The rack (see setRack): its paint, its press, and the pill at the head
    // of a row's band that names its pattern and picks another.
    void paintRack (juce::Graphics&);
    void rackMouseDown (const juce::MouseEvent&);
    std::optional<model::Pattern> rackPatternFor (const model::Generator&) const;
    // What a row lacks to be heard, which its button gets: a backing's file, a
    // singer's voicebank.
    enum class RowNeed { nothing, backing, voice };
    RowNeed rowNeed (const model::Generator&) const;
    static juce::String rowButtonText (RowNeed);

    // That button's place on a row, in Song mode and in the rack; empty for a
    // row that has none. Beside the pinned labels, so it stays in sight
    // however far the song is scrolled.
    juce::Rectangle<float> rowButtonBounds (int row) const;
    int rowButtonAt (juce::Point<float>) const;   // the row, or -1
    void paintRowButton (juce::Graphics&, int row);
    int pressedButtonRow = -1;

    juce::Rectangle<float> rackBandBounds (int row) const;
    juce::Rectangle<float> rackPillBounds (int row, const juce::String& patternName) const;
    void showRackPatternMenu (const model::Generator&, juce::Rectangle<float> pill);

    bool rackMode = false;
    int toolbarInset = 0;
    juce::Component::SafePointer<juce::Component> toolbarLead;
    std::map<juce::String, juce::String> rackPatterns;
    double rackLoopBeats = 4.0;

    // The rack opens fitted to the view -- a two-bar loop drawn at the song's
    // zoom is a postage stamp -- and the song's own zoom is kept to go back to.
    double songPixelsPerBeat = defaultPixelsPerBeat;
    static constexpr double maxRackPixelsPerBeat = 256.0;
    void fitRackToView();
    void paintRuler (juce::Graphics&);
    void paintHeaderCorner (juce::Graphics&);
    void paintRowLabels (juce::Graphics&);

    // A row's label dragged up or down moves its generator, one undo step on
    // release (Song::moveGenerator). The order is the mixer's and the
    // engine's too, and for video tracks it is how they stack: the top row
    // is drawn in front. Both modes: the rack's rows are the same rows.
    //
    // The gap the pointer is nearest, 0 (above the first row) to numRows
    // (below the last), and the index that gap is for the row being moved.
    int rowGapAt (float y) const;
    static int indexForGap (int from, int gap)  { return gap > from ? gap - 1 : gap; }
    void beginRowDrag (const model::Generator&, juce::Point<float>);
    void dragRowTo (RowDrag&, const juce::MouseEvent&);
    void dropRow();
    // The pattern's notes in each repeat, pitch upwards over the box: enough to
    // tell a bassline from a beat at a glance.
    void paintNotePreview (juce::Graphics&, const model::Pattern&, juce::Rectangle<float> box,
                           double repeatBeats, double lengthBeats) const;
    void paintRowDrag (juce::Graphics&);
    void paintVisualClip (juce::Graphics&, const model::Generator&, const model::VisualClip&,
                          juce::Rectangle<float>, juce::Colour, bool selected, bool showGrip);

    // A pad's picture, shrunk to a clip's height once and kept until the
    // file is decoded again (a flipbook saved, a picture replaced).
    juce::Image clipThumbnailFor (const juce::File&);
    struct ClipThumbnail { std::shared_ptr<const void> source; juce::Image image; };
    std::map<juce::String, ClipThumbnail> clipThumbnails;


    void paintAudioClip (juce::Graphics&, const model::AudioClip&, juce::Rectangle<float>,
                         juce::Colour, bool selected, bool showGrip);

    // Whether the generator is heard right now, by the same rules the engine
    // sync and the visual renderer use: its own or its group's mute, and any
    // solo among its kind (sound or pictures) that leaves it out. A reference
    // track is never in the mix but is no less "on" for it, so it is not
    // counted here. Its clips are drawn faded when it is not.
    bool isSilenced (const model::Generator&) const;

    // A clip's chevron and resize grip are drawn only on the clip under the
    // pointer and on selected clips (on a touch screen, only selected ones):
    // drawn on every clip they ate into short clips' names.
    bool showsClipControls (const juce::ValueTree& clipState, bool selected) const;

    // Whether a press at the pointer on this clip's chevron or grip reaches
    // them, matching where they are drawn: with a mouse always (the clip
    // under the pointer is the hovered one), on a touch screen only on a
    // selected clip. Elsewhere the press is a press on the clip.
    bool clipControlsRespond (const juce::ValueTree& clipState) const;

    // Min/max peaks for one audio file, at a fixed resolution over its whole
    // length. Reading a file is far too slow to do inside paint(), and every
    // placement of the same file draws from the same peaks, so they are read
    // once and kept. Empty for anything that could not be read.
    struct WaveformPeaks
    {
        std::vector<float> minima, maxima;   // parallel, one entry per bucket
        double lengthSeconds = 0.0;
    };

    static constexpr int waveformBuckets = 1024;

    const WaveformPeaks& peaksFor (const juce::File&);

    // Where a file drag would land, so the drop can be previewed. An audio row
    // takes the files; anything else means a new generator, which is drawn as
    // a strip under the last row.
    struct FileDropTarget
    {
        int row = -1;        // the row the files land on; -1 means a new generator
        int ghostRow = 0;    // which row to preview on, which is the pointer's when row is -1
        double startBeats = 0.0;
        bool pictures = false;   // pictures onto a visual row, rather than audio files
    };

    // Pictures when the drag holds any and no audio: they go to a visual
    // sampler's row, on its finer grid.
    static bool isPictureDrop (const juce::StringArray& files);
    std::optional<FileDropTarget> fileDropTargetFor (juce::Point<float> position, bool pictures) const;
    void dropPictures (const std::vector<juce::File>&, const FileDropTarget&);
    bool draggingPictures = false;

    juce::MouseCursor cursorFor (juce::Point<float> position, juce::ModifierKeys mods) const;
    void updateHover (juce::Point<float> position);

    juce::UndoManager& undoManager;
    model::Song song { model::Song::create ("empty") };

    juce::String selectedGeneratorId, selectedPatternId;
    double playheadBeats = 0.0;
    PlayheadFollower playheadFollower;
    double pixelsPerBeat = defaultPixelsPerBeat;

    Tool tool = Tool::paint;
    // Symbols alone, as in the piano roll: the toolbar shares its line with
    // the transport, and the tooltips and the help bar name them.
    IconButton paintToolButton { "", Icon::pencil }, selectToolButton { "", Icon::select };
    LatchedKeyButtons latchedKeys;   // the touch build's eraser
    static constexpr int iconToolWidth = forTouch (30, touchTarget::button);
    IconButton zoomOutButton { "", Icon::zoomOut }, zoomInButton { "", Icon::zoomIn };
    IconButton addTrackButton { TRANS ("Generator"), Icon::plus };

    // The clips the user has selected, as the CLIP trees themselves: a
    // ValueTree compares by identity, so this survives any edit that does not
    // remove the clip and needs no ids in the model.
    std::vector<juce::ValueTree> selectedClips;

    // What the host was last told, so a gesture that recomputes the same
    // selection every mouse move (the rubber band) only notifies on a change.
    std::vector<juce::ValueTree> notifiedSelection;
    std::vector<ShortcutHelpBar::Entry> notifiedShortcuts;

    // The drag the last press started, until the release (or Esc) ends it.
    Drag drag;

    // Over a row's name, where the help bar lists what a label does.
    bool hoverLabel = false;
    bool hoverVolume = false;

    // A file drag currently over us, and where it would land.
    std::optional<FileDropTarget> fileDropTarget;

    std::map<juce::String, WaveformPeaks> peakCache;

    // Which generators show their automation lane, and which parameter each
    // one shows. Both keyed by id, like the selection, so neither touches the
    // model or the undo history.
    std::vector<juce::String> expandedGenerators;
    std::map<juce::String, std::pair<juce::String, juce::String>> laneParamChoices;   // id -> (target, param)

    // Where the pointer is, and the bar the paint tool would fill from there.
    // Kept snapped so hovering only repaints when crossing into another slot.
    juce::Point<float> lastMousePosition;
    bool mouseIsOver = false;
    int hoverRow = -1;
    double hoverStartBeats = 0.0;

    // The clip under the pointer, for showsClipControls. Repaints only when
    // the pointer moves onto another clip.
    juce::ValueTree hoverClip;

    // The lane offers its own gestures, so the help bar lists those instead
    // while the pointer is over it.
    bool hoverMarkerLane = false;

    // Same again for an automation lane: -1 when the pointer is anywhere else.
    int hoverLaneRow = -1;

    const juce::MouseCursor eraseCursor;
};

} // namespace carve::app
