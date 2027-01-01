#pragma once

#include <functional>
#include <map>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "KeyScroll.h"
#include "LongPress.h"
#include "TouchUi.h"
#include "SelectionModifiers.h"
#include "TimeSigSupport.h"
#include "model/SongModel.h"
#include "model/Singing.h"
#include "voice/LyricText.h"
#include "voice/SungPitch.h"
#include "NoteLanes.h"
#include "NoteClipboard.h"
#include "NudgeTransactions.h"

namespace carve::app
{

// Piano roll editor for one Pattern. Sized to its content; put it in a
// Viewport.
//
// Two tools, picked from the strip in the toolbar above the roll (or with
// D / E):
//   draw    click empty grid to add a note
//   select  drag empty grid to rubber-band notes
// In both tools a left click on a note selects it (Cmd or Shift extends the
// selection) and dragging it moves the whole selection, Cmd-dragging it moves
// a copy of the selection, a note's right edge resizes it (and the rest of the
// selection with it), right/alt-drag erases every note the cursor sweeps over,
// a right click on the selection deletes all of it, and so does Backspace.
// Holding Shift is the select tool for as long as it is held. The playlist
// reads all of these gestures the same way: SelectionModifiers.h is the list.
//
// Cmd-scroll zooms in time about the pointer. Cmd+C / Cmd+X / Cmd+V copy, cut
// and paste the selection through the system clipboard, Cmd+A selects every
// note, and Q quantises. Holding Ctrl ignores the grid for as long as it is
// held, whatever the toolbar's Snap says.
//
// A velocity lane sits under the roll (PianoRollVelocityLane.h): it is a
// separate component, but the notes it edits and the writes it makes belong
// here, so it drives the roll rather than the model.
//
// Selection is pure UI state: it lives here and never reaches the model, so
// selecting never dirties the document or triggers a resync.
class PianoRollComponent : public juce::Component,
                           public KeepsPressesBack,
                           private FingerEditor,
                           private juce::ValueTree::Listener,
                           private juce::AsyncUpdater
{
public:
    // Two fingers tapped: undo; three: redo. The app's, which has more to do
    // for one than the history does (MainComponent::undoOrRedo).
    std::function<void()> onUndo, onRedo;

    // What a finger is to do next, or that what it did came to nothing: a
    // line for the window to show for a moment.
    std::function<void (const juce::String&)> onFingerNews;

    // How the menu of a held finger comes up; a test answers it itself.
    std::function<void (const juce::PopupMenu&, const juce::PopupMenu::Options&, std::function<void (int)>)> showFingerMenu = showMenuForThisPlatform;

    // For a test to say which finger is which (see TwoFingerScroll::identify).
    TwoFingerScroll& getTwoFingerScroll()  { return twoFingerScroll; }
    void pressWasLong() override  { twoFingerScroll.pressWasLong(); }

    enum class Tool
    {
        draw,
        select,
        pitch     // a UTAU singer's: draws the pitch it sings over the notes
    };

    // Horizontal geometry. Public because the ruler above the roll has to line
    // up with the grid to the pixel, and the only way to guarantee that is to
    // have both of them do the same arithmetic -- which is also why this is a
    // question rather than a constant now: the column is wider when its rows
    // are named sounds, since "Pad 12" and a sample's name do not fit in the
    // three characters a note name needs.
    int getKeyboardWidth() const;

    static constexpr int noteKeyboardWidth = 48;
    static constexpr int drumKeyboardWidth = 108;

    explicit PianoRollComponent (juce::UndoManager& um);
    ~PianoRollComponent() override;

    void setPattern (std::optional<model::Pattern> newPattern);

    // What a row is, for the generators whose notes are named things rather
    // than pitches: a drum machine's circuits, a kit's pads. Without this the
    // roll for a drum kit is a keyboard with fifteen silent lanes and one that
    // happens to be a snare, and the only way to find out which is to draw a
    // note and listen.
    struct DrumRow
    {
        juce::String name;
        bool assigned = true;   // a pad with no sample in it is still a row

        bool operator== (const DrumRow&) const = default;
    };

    // Keyed by MIDI note. Empty means an ordinary keyboard, which is what a
    // synth gets.
    void setDrumMap (std::map<int, DrumRow> newMap);

    // For a singing generator: each note shows its lyric, and a double-click
    // on one types it (Tab and Shift-Tab carry on to the next and previous
    // note). The rows grow to fit the text.
    void setShowsLyrics (bool);
    bool isEditingLyric() const  { return lyricEditor != nullptr; }

    // Whether the singer has a recording for a lyric, sung on this pitch after
    // this lyric (empty: at the start of a phrase). A note it says no to is
    // silent, and is drawn struck through so it does not pass for one that
    // sings. Unset, every note is taken to sing.
    using LyricCheck = std::function<bool (const juce::String& lyric, const juce::String& previousLyric, const model::Note&)>;
    void setLyricCheck (LyricCheck);

    // How the singer reads its lyrics, which is how a line of them is cut
    // into notes (see voice/LyricText.h).
    void setLyricReading (voice::lyrics::Reading reading)  { lyricReading = reading; }
    voice::lyrics::Reading getLyricReading() const          { return lyricReading; }

    // Room kept past the pattern's end, to scroll the ruler's length handle into.
    void setEndRoom (int pixels);

    // Lyrics in bulk, for the Lyrics panel: a line of text poured over a run
    // of notes, a lyric a note in singing order. The run is the selection when
    // two or more notes are selected; from the one selected note to the end
    // when one is; and every note when none is, or when the one is the last,
    // as it is after drawing a melody.
    std::vector<juce::ValueTree> getLyricTargets() const;

    // Every note, in singing order, whatever is selected: what the lyrics
    // strip reads back as the pattern's whole text.
    std::vector<juce::ValueTree> getAllNotesInSingingOrder() const;

    // Those notes' lyrics as the panel opens on them: text that reads back as
    // what they sing, a phrase a line.
    juce::String getLyricText (const std::vector<juce::ValueTree>& notes) const;

    // Drawn on the notes in place of their own until cleared, so the text
    // being typed shows where it lands (and which of it has no recording)
    // before anything is written.
    void setLyricPreview (const std::vector<juce::ValueTree>& notes, const std::vector<juce::String>& lyrics);
    void clearLyricPreview()  { setLyricPreview ({}, {}); }

    // Writes the lyrics to the notes, as far as both go, as one undo step.
    void applyLyrics (const std::vector<juce::ValueTree>& notes, const std::vector<juce::String>& lyrics);

    // Cmd+L on a singer's roll: the owner opens the Lyrics panel.
    std::function<void()> onLyricsRequested;

    // For a break slicer: each note shows how it plays (an arrow back for
    // reverse, a slope for a tape stop, a wedge for a fade, a saw for a
    // buzz), its tune, and its roll as ticks where the slice restarts --
    // as tall as each restart is loud, so a crescendo reads as one.
    void setShowsPlayModes (bool);
    bool showsPlayModes() const  { return showsPlayModesFlag; }

    // The electric bass's per-note techniques (model::Note::Technique): the
    // marks on the notes, and what setTechnique applies to the selection, or
    // with nothing selected to the next note drawn.
    void setShowsTechniques (bool);
    bool showsTechniques() const  { return showsTechniquesFlag; }
    void setTechnique (model::Note::Technique);
    std::optional<model::Note::Technique> getShownTechnique() const;
    void setSlideLength (double beats);   // how long before the note's beat the slide leaves
    std::optional<double> getShownSlideLength() const;
    void setSlideOut (double signedBeats);   // 0 none, negative down, positive up
    std::optional<double> getShownSlideOut() const;

    // What the selection plays: set from the roll's play-mode bar, as one
    // undo step. Nothing is kept for the next note -- a slice drawn after a
    // reversed one should not come out reversed too, so a new note is always
    // a plain one.
    void setPlayMode (model::Note::PlayMode);
    void setRetrigger (int divisionsPerBeat);
    void setBuzzPitch (int midiNote);
    void setBuzzRamped (bool);
    void setTune (int semitones);
    void setRollDynamics (model::Note::RollDynamics);
    void setRollStep (int semitones);

    // Everything back to a plain note: forward, no roll, no tune, no climb. For the
    // selection, as one step.
    void resetPlayModes();

    // The selection's setting when every selected note agrees, nothing when
    // they differ; a plain note's when nothing is selected.
    std::optional<model::Note::PlayMode> getShownPlayMode() const;
    std::optional<int> getShownRetrigger() const;
    std::optional<int> getShownBuzzPitch() const;
    std::optional<bool> getShownBuzzRamped() const;
    std::optional<int> getShownTune() const;
    std::optional<model::Note::RollDynamics> getShownRollDynamics() const;
    std::optional<int> getShownRollStep() const;

    // A UTAU singer's per-note timing (model::Note::SingParam), set from the
    // roll's sing bar. Unlike the play modes this begins no undo step of its
    // own: a knob drag writes many values, and the bar begins one step when
    // the drag does, so the whole turn undoes at once.
    void setSingParam (model::Note::SingParam, int value);
    std::optional<int> getShownSingParam (model::Note::SingParam) const;
    // Its voice colour (model::Note::getSingColour), an undo step of its own.
    // Shown: the one set on every note selected, none set included; nothing
    // where they differ.
    void setSingColour (const std::optional<juce::String>&);
    std::optional<std::optional<juce::String>> getShownSingColour() const;
    // The selection's only note, if exactly one is selected.
    std::optional<model::Note> getSoleSelectedNote() const;

    // The rows worth looking at: the span of the drum map, or nothing at all
    // when there is no map and one row is as good as another.
    std::optional<juce::Range<int>> getDrumPitchRange() const;

    // Where a pitch sits in the roll's own coordinates, for a container that
    // has to scroll to it.
    int pitchToViewY (int pitch) const;
    int beatToViewX (double beat) const  { return (int) beatToX (beat); }

    // The notes of the pattern on screen, empty when there is none. The
    // velocity lane draws one bar per note and needs them all.
    std::vector<model::Note> getNotes() const;
    bool isNoteSelected (const model::Note& note) const  { return isSelected (note.state); }

    // For a singer whose pitch can be drawn (GeneratorTypeInfo::drawsSungPitch):
    // what its voice does to the pitch by itself (a UTAU singer's Vibrato, its
    // Rate and Portamento; the modelled one's Expression and Speed), asked for as the roll
    // paints so a knob turned elsewhere is drawn next time round. Set, the
    // roll draws the line the singer sings over the notes -- the notes,
    // glided into and vibrated (model::singing::lineSegments), plus the pitch drawn by hand
    // (Pattern::Controller::singPitch) -- and offers the pitch tool, which
    // draws that line where the pointer goes. Unset for every other
    // generator.
    using SingingVoice = model::singing::LineVoice;

    void setSingingVoice (std::function<std::optional<SingingVoice>()>);
    bool singsPitch() const  { return getSingingVoice != nullptr; }

    // The song, wanted only for its time signature map. A pattern is not a
    // position in the song, so the roll cannot work out its signature from
    // what it edits and has to be told which song the pattern belongs to.
    // Optional because the window exists before a song reaches it; until one
    // does, the roll counts 4/4.
    void setSong (model::Song newSong);

    // Which signature the roll draws its bar lines in.
    //
    // A pattern can be placed at several points in the song, and those points
    // can be under different signatures, so no signature is *the* pattern's.
    // What is picked is the one the song opens in: it is the only signature
    // that is a property of the song rather than of one placement, and it does
    // not move when the user drags a clip across a signature change. A song
    // written throughout in 6/8 therefore gets three-beat bars here; a 4/4 song
    // with a 7/8 bridge still gets 4/4, and the toolbar says which it is.
    model::TimeSignature getGridTimeSig() const;
    double getBeatsPerBar() const  { return getGridTimeSig().getBeatsPerBar(); }

    double xToBeat (float x) const;
    float beatToX (double beat) const;

    // Length of the pattern being edited, or of the placeholder grid shown
    // when there is none.
    double getLengthBeats() const;

    // Fired when a gesture asks for the pitch under the cursor to be heard:
    // clicking an existing note, creating one, or dragging one onto a new row.
    // Left unset the roll stays silent; the owner wires this to the engine.
    std::function<void (int pitch, int velocity)> onPreviewNote;

    // Fired when the zoom changed, so the ruler can redraw at the new scale:
    // it derives its geometry from ours, and nothing else tells it.
    std::function<void()> onViewChanged;

    // Fired when anything the shortcut help bar describes changed - the tool,
    // the selection, or a held modifier that changes what a drag would do.
    std::function<void()> onShortcutContextChanged;

    // Fired when the notes themselves changed, so the velocity lane can
    // redraw: it is a sibling rather than a child, so our own repaint() misses
    // it, and a velocity edit changes nothing the two callbacks above report.
    //
    // Once per turn of the message loop, however many changes that turn
    // made: what listens to it reads the whole pattern (the lyrics bar spells
    // out every note's lyric), and a UST import makes a change for every
    // point of its pitch -- tens of thousands, each of which paid for the
    // whole pattern, and the import held the iPad for minutes.
    std::function<void()> onNotesChanged;

    // View settings, driven by the toolbar above the roll. The grid unit and
    // the snap flag describe how the song is *edited*, not what it is, so
    // neither of them touches the model.
    void setGridBeats (double beats);
    void setSnapEnabled (bool shouldSnap);
    double getGridBeats() const  { return gridBeats; }
    bool isSnapEnabled() const   { return snapEnabled; }

    // Whether a gesture made with these modifiers snaps: the toolbar's toggle,
    // unless the override key is held (see SelectionModifiers.h). Every place
    // that snaps asks this, and so does the window's help bar.
    bool isSnapActive (const juce::ModifierKeys& mods) const
    {
        return snapEnabled && ! selection::isSnapOverrideModifier (mods);
    }

    void setTool (Tool newTool);
    Tool getTool() const  { return tool; }

    bool selectsWithDrags() const override  { return tool == Tool::select; }   // see OneFinger.h

    // Holding shift is the select tool for as long as it is held, whatever the
    // toolbar says (see SelectionModifiers.h). Every gesture that asks "which
    // tool is this?" asks this instead -- and so does the window's shortcut
    // bar, which has to say what the roll would really do.
    Tool getEffectiveTool (const juce::ModifierKeys& mods) const
    {
        // A finger may pick a range with the pen, and a pencil draw with the
        // select tool.
        if (fingerDoes != Does::nothing)
            return fingerDoes == Does::band ? Tool::select : fingerDoes == Does::draw ? Tool::draw : tool;

        return selection::isSelectToolOverride (mods) ? Tool::select : tool;
    }
    int getNumSelectedNotes() const  { return (int) selectedNotes.size(); }

    // Every note of the pattern, which is what Cmd+A asks for.
    void selectAllNotes();
    void deselectAll()  { clearSelection(); }

    // Whether a double click on a note types what it sings.
    bool takesLyrics() const  { return showsLyrics; }

    // What the menu's Transpose moves: the selection, or every note with none
    // selected. No notes where up and down is no pitch, on a drum's rows (the
    // arrow keys leave those alone too), or while a drag has hold of them.
    struct TransposeTarget
    {
        int numNotes = 0;
        bool isSelection = false;
        int lowestPitch = 0, highestPitch = 0;
        juce::ValueTree inPattern {};
    };

    TransposeTarget getTransposeTarget() const;

    // Moves all of them, as one step of undo and by their pitch alone, or,
    // where one would leave the keyboard, none: false then.
    bool transpose (int semitones);

    //==============================================================================
    // The selection handled as a whole, from the iPad's note bar (see
    // NoteActionBar in PianoRollWindow.h): a finger has no right button, and
    // the edge of a short note is a sliver to aim at, so the bar under the
    // selection carries handles to drag instead.
    //
    // The selection's outline, in this component's coordinates; empty when
    // nothing is selected.
    juce::Rectangle<float> getSelectionBounds() const;

    // A handle drag: begin, then any number of moves or stretches measured
    // from where the selection was when it began, then end. One step of undo
    // for the whole drag. Moves and stretches snap the way the roll's own
    // drags do, and clamp the same way, so a chord keeps its shape at the ends
    // of the pattern and the keyboard.
    void beginHandleGesture();
    void moveSelectionBy (double deltaBeats, int deltaPitch);
    void stretchSelectionBy (double deltaBeats);
    void endHandleGesture();
    int getPitchRowHeight() const  { return getRowHeight(); }   // what one semitone of drag is

    // A copy of the selection laid straight after it -- on the next grid line
    // past its end -- and selected in its place, so that tapping again keeps
    // extending the phrase. What does not fit in the pattern is left out.
    void duplicateSelection();

    // Inside a handle gesture: copies of the selection in its place, selected
    // instead of it, so the rest of the gesture moves the copies and leaves
    // the originals behind.
    void duplicateSelectionForHandle()  { duplicateSelectionForDrag(); }

    void deleteSelectedNotes()  { deleteSelection(); }

    // A drum pattern's rows are instruments, not pitches: moving a hit up a row
    // makes it another drum, so a handle drag there moves in time only.
    bool showsDrumRows() const  { return ! drumMap.empty(); }

    //==============================================================================
    // Velocity lane support. The lane owns the geometry of its bars, because
    // only it knows how tall it is; the pattern, the selection and the undo
    // manager live here, so the writes stay here too.
    //
    // What a lane drag is allowed to touch: with a selection up, only the
    // selected notes answer to it, so that sweeping across a phrase cannot
    // quietly rewrite the neighbours the user had just ruled out. With nothing
    // selected, whatever the pointer sweeps is fair game -- which is the quick
    // way to dial in a hi-hat line without selecting anything first.
    bool isVelocityEditable (const model::Note& note) const;

    // One transaction per lane drag, the same rule the roll's own gestures
    // follow, so a whole sweep undoes in one step. It also snapshots the
    // selection's values of the lane's kind, which is what
    // offsetSelectionLaneValue measures from.
    void beginLaneGesture (lanes::Kind);
    void setNoteLaneValue (const model::Note& note, int value);

    // A lane drag that began on one of several selected notes moves them all
    // by the same amount: a chord that was voiced quieter on top should stay
    // voiced that way when the whole thing is brought down. Measured from the
    // values at the start of the gesture and clamped note by note, so a
    // note pinned at the floor does not drag the rest with it and comes back
    // up with them when the pointer returns.
    void offsetSelectionLaneValue (int delta);

    // The controller lanes: a stroke of the pen from one (beat, value) to
    // another replaces the curve under it with a line between the two, and
    // the eraser takes the points it passes over. Both inside the gesture
    // beginLaneGesture opened.
    std::vector<model::Pattern::ControllerPoint> getControllerPoints (model::Pattern::Controller) const;
    void drawControllerStroke (model::Pattern::Controller, double fromBeat, float fromValue,
                               double toBeat, float toValue);
    void eraseControllerStroke (model::Pattern::Controller, double fromBeat, double toBeat);

    //==============================================================================
    // Quantise. Note starts are pulled towards the nearest grid unit by
    // `strength` (0 leaves them alone, 1 puts them exactly on it), and every
    // other division is pushed late by `swing`, on the scale sequencers print
    // it on: 0.5 is straight, 2/3 the triplet feel, 0.75 dotted. Strength is
    // 0..1, swing 0.5..1 (see gestures::QuantiseSettings); both are clamped.
    //
    // The settings live here rather than in the panel that edits them, so that
    // the Q key can repeat the last quantise without the panel being open.
    void setQuantiseSettings (double strength, double swing);
    double getQuantiseStrength() const  { return quantiseStrength; }
    double getQuantiseSwing() const     { return quantiseSwing; }

    // Quantises the selected notes, or the whole pattern when nothing is
    // selected -- what every other DAW's Q does. With nothing picked out the
    // part is what is meant; with a selection, it is what was picked out, so
    // a pushed fill or a deliberately late note can be left alone.
    void quantiseNotes();

    //==============================================================================
    // Clipboard, as XML on the app's clipboard (the system's on the desktop,
    // see AppClipboard.h) so a copy in one pattern editor can be pasted into
    // another. Content that is not ours is ignored.
    bool copySelection() const;
    void cutSelection();
    void pasteNotes();

    // The touch build's paste button: the notes on the clipboard, the
    // block's start on the playhead -- on the grid line at or before it --
    // at the pitches they were copied at. The playhead is put where the
    // paste should go by a tap on the ruler. Where it is not in this pattern
    // (playing elsewhere), the notes go back where they were
    // copied from. False when the clipboard held no notes.
    //
    // On iOS the clipboard is the app's own (see AppClipboard.h), so this
    // never brings up the system's "Allow Paste" prompt.
    bool pasteAtPlayhead();

    // The same with the payload given rather than read off the clipboard:
    // for the playground, which must not overwrite the user's clipboard to
    // show the state.
    bool pasteAtPlayheadFrom (const juce::String& clipboardText);

    // Zoom about the middle of what is on screen; the pointer-anchored version
    // is the cmd-scroll gesture and stays private.
    void zoomBy (double factor);
    double getPixelsPerBeat() const  { return pixelsPerBeat; }

    // The song's opening tempo as ms a beat, which the singer's line and
    // phoneme band are drawn at; the undo manager edits go through.
    double getMsPerBeat() const  { return msPerBeat(); }

    // Selects that note and nothing else, as a click on it would.
    void selectOnly (const model::Note& note)  { setSelection ({ note.state }); }
    void selectNotes (std::vector<juce::ValueTree> notes)  { setSelection (std::move (notes)); }
    juce::UndoManager& getUndoManager()  { return undoManager; }

    // Vertical zoom: how tall a row is, as a multiple of the desktop's size,
    // keeping the pitch in the middle of the view where it was. A finger needs
    // a taller row than a pointer does, so the touch build starts at twice the
    // height (see defaultRowZoom). Drum and lyric rows, which carry text, never
    // go below their own size.
    void setRowZoom (double zoom);

    // Modifier keys held down for every press, from toggles in the touch
    // build's toolbar: Alt is the eraser there, Shift adds a tapped note to the
    // selection (see SelectionModifiers.h). None on the desktop.
    void setTouchModifiers (juce::ModifierKeys mods)  { touchModifiers = mods; }

    // The rows were made taller or shorter by a pinch or a key, which the window
    // remembers the way it remembers its own buttons' zoom.
    std::function<void()> onRowZoomChanged;

    // A step from the size on screen, not from a smaller one kept for pitch
    // rows: drum and lyric rows stop at their own size, and presses past that
    // must not have to be undone before the rows grow again.
    void rowZoomBy (double factor);
    double getRowZoom() const  { return rowZoom; }
    static constexpr double defaultRowZoom = isTouchUi ? 2.0 : 1.0;
    static constexpr double minRowZoom = 0.75, maxRowZoom = 3.0;

    // Where in this pattern the transport currently is, in pattern beats, or
    // nothing while it is playing somewhere the pattern is not placed. The
    // owner works this out from the playlist; the roll only draws the line.
    void setPlayheadBeat (std::optional<double>);

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scaleFactor) override;
    void modifierKeysChanged (const juce::ModifierKeys&) override;
    bool keyPressed (const juce::KeyPress&) override;

    // The keys that zoom and scroll, and nothing else: what the window asks
    // for when the keyboard is with something other than the grid.
    bool handleViewKey (const juce::KeyPress&);
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    // A note row is as short as a note needs to be. A drum lane is not: it
    // carries the sound's name, and a name the app has to shrink to fit is
    // exactly the text the minimum font size exists to stop (see Fonts.h).
    static constexpr int noteRowHeight = 12;
    static constexpr int drumRowHeight = 16;
    static constexpr int lyricRowHeight = 16;   // a lyric is text too, and the same rule holds

    bool rowsCarryText() const  { return ! drumMap.empty() || showsLyrics; }

    int getRowHeight() const
    {
        if (rowsCarryText())
            return juce::roundToInt ((! drumMap.empty() ? drumRowHeight : lyricRowHeight) * juce::jmax (1.0, rowZoom));

        return juce::roundToInt (noteRowHeight * rowZoom);
    }

    double rowZoom = defaultRowZoom;

    // Every note MIDI has. A narrower roll (it was C1..C7) left the notes of
    // an imported song outside it heard but not seen, and out of reach; the
    // view opens centred on the pattern's notes, so the extra rows cost
    // nothing but scrolling.
    static constexpr int lowestPitch = model::Note::lowestMidiNote;
    static constexpr int highestPitch = model::Note::highestMidiNote;
    static constexpr float resizeZoneWidth = isTouchUi ? 14.0f : 6.0f;   // a fingertip is wider than a pointer

    // How far outside a selected note's bounds a right click still counts as
    // on it: the width of the selection outline, and a little more, since the
    // rows are short and a secondary click on a trackpad lands a pixel or two
    // from where the pointer was.
    static constexpr float selectedNoteHitSlack = 3.0f;
    static constexpr double defaultLengthBeats = 16.0;   // grid shown with no pattern loaded
    static constexpr int defaultNoteVelocity = 100;

    // Zoom limits, in pixels per beat. The default is what the roll used to be
    // fixed at; the bottom of the range is where a bar is still ~24px wide,
    // which is about as far out as the grid stays meaningful, and the top is
    // roughly one bar per screenful.
    static constexpr double defaultPixelsPerBeat = 96.0;
    static constexpr double minPixelsPerBeat = 6.0;
    static constexpr double maxPixelsPerBeat = 512.0;

    // Shortest note the mouse can produce with snapping off. Small enough to
    // feel free, large enough to stay clickable.
    static constexpr double freeMinLengthBeats = 1.0 / 32.0;

    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { patternChanged(); }
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override              { patternChanged(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override       { patternChanged(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override               { patternChanged(); }
    void valueTreeParentChanged (juce::ValueTree&) override                             {}

    void patternChanged();
    void handleAsyncUpdate() override  { notifyNotesChanged(); }
    void gridTimeSigChanged();
    void updateSize();
    int endRoom = 0;   // see setEndRoom
    int yToPitch (float y) const;
    float pitchToY (int pitch) const;
    juce::Rectangle<float> noteBounds (const model::Note&) const;
    std::optional<model::Note> noteAt (juce::Point<float>) const;

    // Lyric editing: a text box over the note being typed into. Committed on
    // Return, Tab, Shift-Tab or a click elsewhere, each one undo step;
    // abandoned on Escape.
    class LyricEditor;
    void beginLyricEdit (const model::Note&);
    void endLyricEdit (bool commit);
    void stepLyricEdit (int direction);   // commit, then edit the note after (+1) or before (-1)

    bool showsLyrics = false;
    bool showsPlayModesFlag = false;
    bool showsTechniquesFlag = false;
    inline static model::Note::Technique techniqueBrush = model::Note::Technique::automatic;
    inline static double slideLengthBrush = model::Note::defaultSlideLength, slideOutBrush = 0.0;
    void paintTechniques (juce::Graphics&) const;

    // The selection's value of one note setting when all agree, nothing
    // when they differ, the brush's when nothing is selected; and the same
    // setting written to the brush and to every selected note as one step.
    template <typename Value, typename Getter>
    std::optional<Value> shownSetting (Value brush, Getter get) const;
    template <typename Setter>
    void applyToSelection (Setter set);

    void paintPlayMode (juce::Graphics&, const model::Note&, juce::Rectangle<float> bounds) const;
    std::unique_ptr<LyricEditor> lyricEditor;
    juce::ValueTree lyricNote;
    juce::String lyricNotePrevious;   // what the note being typed into follows on from
    LyricCheck lyricCheck;
    voice::lyrics::Reading lyricReading = voice::lyrics::Reading::voicebank;
    std::vector<std::pair<juce::ValueTree, juce::String>> lyricPreview;

    // What a note is shown and checked as singing: the preview's lyric while
    // there is one for it, else its own.
    juce::String shownLyricOf (const model::Note&) const;

    // The notes the singer has nothing to sing with, by the rule above.
    std::vector<juce::ValueTree> findSilentNotes() const;
    void updateLyricEditorColour();
    bool isOverResizeZone (const model::Note&, juce::Point<float>) const;

    // Whether a press is on one of the selected notes, counting the selection
    // outline drawn around them as part of the note. See mouseDown for why
    // the exact hit test is not enough here.
    bool isOnSelectedNote (juce::Point<float>) const;

    // The grid a gesture made with these modifiers lands on, or the beat
    // untouched when it is not snapping.
    double snapDown (double beat, const juce::ModifierKeys& mods) const;
    double snapUp (double beat, const juce::ModifierKeys& mods) const;
    double snapNearest (double beat, const juce::ModifierKeys& mods) const;
    double minLengthBeats (const juce::ModifierKeys& mods) const;

    juce::Viewport* getViewport() const;
    KeyScroll keyScroll;

    // Two fingers scroll (see TouchUi.h); the gesture the first finger began
    // is taken back when the second arrives.
    TwoFingerScroll twoFingerScroll;
    bool startsDrawing (const juce::MouseEvent&) const;   // see TwoFingerScroll

    std::optional<Place> fingerIsOn (const juce::MouseEvent&) const override;
    void setFingerDoes (Does does) override;
    void fingerErases (const juce::MouseEvent&) override;
    void fingerHeld (const juce::MouseEvent&) override;
    void fingerHoldTakenBack() override;
    Edges edgesFor (Does) const override;
    void fingerMenu (const juce::MouseEvent&) override;
    void showGridMenu (double beat, juce::Rectangle<int> screenArea);
    void showNoteMenu (juce::Rectangle<int> screenArea);
    void tellFinger (const juce::String& news) const  { if (onFingerNews) onFingerNews (news); }

    // The note a finger is on: the selected one, where notes lie over each
    // other.
    std::optional<model::Note> noteUnderFinger (juce::Point<float>) const;

    // The selected note a drag from there moves, which reaches further than it
    // is drawn (FingerReach.h).
    std::optional<model::Note> noteToMove (juce::Point<float>) const;
    Place placeUnderFinger (juce::Point<float>) const;

    // What the mouse calls under way are, when they are a finger's.
    Does fingerDoes = Does::nothing;

    // The note or the empty cell a finger is held on, outlined.
    juce::Rectangle<float> heldCell;

    // Drawing along a drag: a note as long as the grid's step in each cell
    // passed that has none.
    void drawNotesAlong (juce::Point<float> from, juce::Point<float> to);
    juce::Point<float> lastDrawPosition;
    juce::ModifierKeys touchModifiers;
    void cancelGesture (const juce::MouseEvent&);

    // What was selected when the first finger came down, for a scroll that
    // takes its gesture back to leave as it was.
    std::vector<juce::ValueTree> selectionAtPress;

    // Esc during a drag: whatever it did so far is taken back, and the rest of
    // the drag does nothing. False when no drag was under way.
    bool cancelDrag();

    // The arrow keys: the selection moved by whole steps -- deltaBeats in
    // time, deltaPitch in semitones -- clamped the way a drag is. Presses in
    // quick succession are one step of undo (NudgeTransactions.h).
    bool nudgeSelection (double deltaBeats, int deltaPitch);
    NudgeTransactions nudgeTransactions { "Nudge notes" };

    void setPixelsPerBeat (double newPixelsPerBeat, float anchorX);

    // Which key means what is shared with the playlist: SelectionModifiers.h.
    static bool isEraseGesture (const juce::ModifierKeys& mods)       { return selection::isEraseGesture (mods); }
    static bool isDuplicateModifier (const juce::ModifierKeys& mods)  { return selection::isDuplicateModifier (mods); }

    juce::MouseCursor cursorFor (juce::Point<float>, const juce::ModifierKeys&) const;
    void updateCursor (const juce::MouseEvent&);

    // Adds a note where the pointer is, at the last length used, and selects
    // it: a click with the draw tool, a double click with the select tool. It
    // is left as draggedNote. The caller opens the transaction.
    void addNoteAt (juce::Point<float>, const juce::ModifierKeys&);

    // The note itself, with what the brushes give a new one, left as
    // draggedNote and played.
    void addNote (double start, double length, int pitch);

    void eraseAt (juce::Point<float>);
    void eraseAlong (juce::Point<float> from, juce::Point<float> to);

    // Selection (UI state only)
    bool isSelected (const juce::ValueTree& note) const;
    void selectNote (const model::Note&, bool extend);
    void setSelection (std::vector<juce::ValueTree> newSelection);
    void clearSelection();
    void pruneSelection();
    void beginSelectionDrag();
    void dragSelectionTo (double anchorStart, int anchorPitch);

    // Lengthens or shortens every note the resize drag is touching by the
    // same amount, measured from where each was when the drag began and
    // clamped against the end of the pattern note by note.
    void resizeSelectionBy (double deltaBeats, const juce::ModifierKeys& mods);
    void deleteSelection();
    void updateRubberBand (juce::Point<float> position);

    // Where a keyboard paste puts the notes: see the .cpp for why it is the
    // grid line under the pointer, or the playhead's with the pointer off the
    // grid. Nothing puts them back where they were copied from.
    std::optional<double> getPasteTargetBeat() const;

    // The beat a paste at this x lands on: the grid line at or before it.
    double pasteBeatAt (float x, const juce::ModifierKeys& mods) const;

    // The grid line at or before the playhead; nothing while it is not in
    // this pattern.
    std::optional<double> getPlayheadPasteBeat() const;

    // Scrolls the selection's rows into view, if they are not.
    void revealSelection();
    void reveal (juce::Rectangle<float> bounds);
    juce::Rectangle<float> boundsOf (const std::vector<juce::ValueTree>& notes) const;
    std::vector<juce::ValueTree> notesToTranspose() const;

    noteclipboard::Limits clipboardLimits() const
    {
        return { lowestPitch, highestPitch, freeMinLengthBeats, defaultNoteVelocity };
    }

    // Pastes with the block's start on this beat, or where it was copied
    // from with none, and selects what landed.
    void pastePayload (const noteclipboard::Payload& payload, std::optional<double> targetBeat);

    void notifyNotesChanged() const
    {
        if (onNotesChanged)
            onNotesChanged();
    }

    void notifyShortcutContext() const
    {
        if (onShortcutContextChanged)
            onShortcutContextChanged();
    }

    // Plays the key under y in the keyboard column, unless it is the one the
    // gesture played last (see lastKeyPlayed).
    void playKeyAt (float y);
    int lastKeyPlayed = -1;   // the key this keyboard gesture last played; -1 between gestures

    void previewNote (int pitch, int velocity) const
    {
        if (onPreviewNote)
            onPreviewNote (pitch, velocity);
    }

    juce::UndoManager& undoManager;
    std::optional<model::Pattern> pattern;
    std::optional<model::Song> song;
    TimeSigWatcher timeSigWatcher;

    double gridBeats = 0.25;   // 16th-note grid
    bool snapEnabled = true;
    double pixelsPerBeat = defaultPixelsPerBeat;
    std::optional<double> playheadBeat;
    Tool tool = Tool::draw;

    enum class DragMode { none, move, resize, erase, rubberBand, pitch, keyboard, drawAlong };
    DragMode dragMode = DragMode::none;
    std::optional<model::Note> draggedNote;
    double grabOffsetBeats = 0.0;
    juce::Point<float> dragStartPosition;    // where the press landed, which a move measures from
    juce::Point<float> lastErasePosition;

    // The pitch tool.
    using PitchSegment = model::singing::LineSegment;

    std::function<std::optional<SingingVoice>()> getSingingVoice;
    juce::Point<float> lastPitchPosition;
    bool pitchResetting = false;

    std::vector<PitchSegment> pitchSegments() const;

    // Where several notes sound at once (model::singing::polyphonicSpans):
    // the drawn pitch moves all of them alike, so the line is not drawn
    // there, and the pitch tool leaves the drawn pitch there as it is -- all
    // but putting it back to rest. Outside them the line is the one the
    // singer sings, chords joined top to top (model::singing::linksOf).
    std::vector<model::singing::BeatSpan> lineGaps() const;
    bool isInLineGap (double beat) const;

    double msPerBeat() const;
    static std::optional<double> autoPitchAt (const std::vector<PitchSegment>& segments, double beat, double mpb, bool withVibrato)
    {
        return model::singing::linePitchAt (segments, beat, mpb, withVibrato);
    }
    double midiAtY (float y) const;
    float yForMidi (double midi) const;
    void drawPitchStroke (juce::Point<float> from, juce::Point<float> to);
    void paintSungPitch (juce::Graphics&) const;

    // New notes are drawn at the length of the last resize. Static, because
    // the editor window is destroyed on close and built again on the next
    // open, and what the user last asked for should outlive the window it
    // was asked in. The velocity is not carried the same way: a note turned
    // down in the lane is that note's business, and the next one drawn
    // comes at defaultNoteVelocity whatever was edited before it.
    inline static double lastNoteLength = 0.5;

    std::map<int, DrumRow> drumMap;

    double quantiseStrength = 1.0;
    double quantiseSwing = 0.5;   // straight: see gestures::QuantiseSettings

    // The notes the user has selected, as the NOTE trees themselves: a
    // ValueTree compares by identity, so this survives any edit that does not
    // remove the note and needs no ids in the model.
    std::vector<juce::ValueTree> selectedNotes;


    // Move drag: where the whole selection started, so every move is measured
    // from the beginning of the gesture rather than from the last event.
    std::vector<double> dragOriginStarts;    // parallel to selectedNotes
    std::vector<int> dragOriginPitches;      // ditto
    double dragAnchorOriginStart = 0.0;
    int dragAnchorOriginPitch = 0;
    int dragLastPitch = 0;                   // last pitch previewed during the drag

    // Resize drag: the notes it writes to -- the whole selection when the
    // grabbed note is part of it, otherwise just that note -- and how long
    // each was at the press, so the whole drag is measured from there rather
    // than creeping from wherever the last event left them.
    std::vector<juce::ValueTree> resizeTargets;
    std::vector<double> resizeOriginLengths;   // parallel to resizeTargets
    bool handleGestureStretched = false;   // the note bar's drag changed lengths, not only places

    // Velocity gesture: what the selection was at the press, for the same
    // reason. Parallel to selectedNotes as it stood then; a selection that
    // changes under the gesture ends it (see offsetSelectionLaneValue).
    std::vector<juce::ValueTree> velocityOriginNotes;
    std::vector<int> velocityOrigins;
    lanes::Kind laneGestureKind = lanes::Kind::velocity;

    // Cmd went down on a note that was already selected. Which gesture that is
    // depends on what happens next: a drag copies the selection and moves the
    // copy, a click without one takes the note out of the selection. So it is
    // held here until the mouse says which.
    bool pendingDuplicate = false;
    std::optional<model::Note> pendingToggleNote;

    // Replaces the selection with a copy of itself, for a duplicate drag.
    // Returns false if there was nothing to copy, which leaves the drag a
    // plain move.
    bool duplicateSelectionForDrag();

    // The modifier pressed part way through a move: the notes being dragged
    // carry on, and copies are put down where they started, so the result is
    // the same as having held it from the press. Released again before the
    // mouse goes up, those copies are taken back. Held here so they can be.
    std::vector<juce::ValueTree> originCopies;
    void syncDragDuplicate (const juce::ModifierKeys& mods);

    // Rubber band, plus the selection it started from so Cmd/Shift adds to it.
    juce::Rectangle<float> rubberBand;
    juce::Point<float> rubberBandAnchor;
    std::vector<juce::ValueTree> rubberBandBaseSelection;
};

} // namespace carve::app
