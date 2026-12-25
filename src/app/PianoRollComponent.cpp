// The piano roll's grid: what it shows (song, pattern, drum map), its size,
// zoom and snapping, hit-testing notes, quantising and the clipboard. The
// rest is split by what it does:
//
//   PianoRollPaint.cpp          drawing the grid, the keyboard and the notes
//   PianoRollMouse.cpp          the mouse and keyboard gestures
//   PianoRollSelection.cpp      the selection, moving and resizing it, the lanes
//   PianoRollNoteSettings.cpp   play modes, techniques, slides, singing settings
//   PianoRollSinging.cpp        the sung pitch line and lyric editing

#include "PianoRollComponent.h"
#include "PianoRollLyricEditor.h"
#include "AppClipboard.h"
#include "NoteClipboard.h"
#include "NoteGestures.h"
#include "TimelineView.h"
#include "base/PerfProbe.h"

#include <cmath>
#include <utility>

namespace carve::app
{

PianoRollComponent::PianoRollComponent (juce::UndoManager& um)
    : undoManager (um)
{
    // the tool keys, the zoom keys and Backspace are ours once the roll is clicked
    setWantsKeyboardFocus (true);

    // Two fingers spread or closed zoom about the point between them: apart
    // sideways stretches time, apart up and down makes the rows taller.
    twoFingerScroll.setEditor (*this);
    twoFingerScroll.startsDrawing = [this] (const juce::MouseEvent& e) { return startsDrawing (e); };
    twoFingerScroll.onTap = [this] (int fingers)
    {
        if (const auto& wanted = fingers == 2 ? onUndo : onRedo)
            wanted();
    };
    twoFingerScroll.onPinch = [this] (const TwoFingerScroll::Pinch& pinch)
    {
        if (pinch.scaleX != 1.0)
            setPixelsPerBeat (pixelsPerBeat * pinch.scaleX, getLocalPoint (nullptr, pinch.centre).toFloat().x);

        if (pinch.scaleY != 1.0)
        {
            setRowZoom (rowZoom * pinch.scaleY);

            if (onRowZoomChanged)
                onRowZoomChanged();
        }
    };

    timeSigWatcher.onChanged = [this] { gridTimeSigChanged(); };

    updateSize();
}

PianoRollComponent::~PianoRollComponent()
{
    if (pattern)
        pattern->state.removeListener (this);
}

void PianoRollComponent::setSong (model::Song newSong)
{
    song = std::move (newSong);
    timeSigWatcher.setSong (song->state);
    gridTimeSigChanged();
}

// Only where the bar lines fall changes: the pattern, and so the roll's own
// size, is untouched. The ruler is told because it copies our arithmetic
// rather than doing its own, and nothing else would tell it.
void PianoRollComponent::gridTimeSigChanged()
{
    repaint();

    if (onViewChanged)
        onViewChanged();
}

model::TimeSignature PianoRollComponent::getGridTimeSig() const
{
    // Beat 0: see the header for why the song's opening signature is the one a
    // pattern -- which sits at no particular point in the song -- is drawn in.
    return song ? song->getTimeSigAt (0.0) : model::TimeSignature();
}

void PianoRollComponent::setDrumMap (std::map<int, DrumRow> newMap)
{
    if (drumMap == newMap)
        return;

    const auto widthBefore = getKeyboardWidth();
    const auto rowHeightBefore = getRowHeight();
    drumMap = std::move (newMap);

    // The column's width is part of the roll's own width, so a map arriving
    // resizes it -- and the ruler, which measures from the same number. A map
    // arriving or leaving also changes how tall a row is, which is the roll's
    // height.
    if (getKeyboardWidth() != widthBefore || getRowHeight() != rowHeightBefore)
        updateSize();

    repaint();
}

int PianoRollComponent::getKeyboardWidth() const
{
    return drumMap.empty() ? noteKeyboardWidth : drumKeyboardWidth;
}

int PianoRollComponent::pitchToViewY (int pitch) const
{
    return (int) pitchToY (juce::jlimit (lowestPitch, highestPitch, pitch));
}

std::optional<juce::Range<int>> PianoRollComponent::getDrumPitchRange() const
{
    if (drumMap.empty())
        return std::nullopt;

    return juce::Range<int> (drumMap.begin()->first, drumMap.rbegin()->first);
}

void PianoRollComponent::setPattern (std::optional<model::Pattern> newPattern)
{
    // The same pattern again is nothing to do -- and everything below would
    // be harm: the host retargets the editor after every sync, and a sync
    // follows every note edit, so this arrives between the mouse events of a
    // drag. Dropping the drag and the selection here is what made a resize
    // stop after its first step and left the next note at the old length.
    if (pattern && newPattern && pattern->state == newPattern->state)
        return;

    if (pattern)
        pattern->state.removeListener (this);

    // A lyric half typed into the pattern being left still belongs to it.
    endLyricEdit (true);
    lyricPreview.clear();

    pattern = std::move (newPattern);
    dragMode = DragMode::none;
    draggedNote.reset();
    twoFingerScroll.contentChanged();

    // the selection belongs to the pattern that was on screen, not to the roll
    selectedNotes.clear();
    rubberBandBaseSelection.clear();
    rubberBand = {};

    if (pattern)
        pattern->state.addListener (this);

    updateSize();
    notifyShortcutContext();
    cancelPendingUpdate();
    notifyNotesChanged();
    repaint();
}

void PianoRollComponent::setGridBeats (double beats)
{
    // exactlyEqual because the question is "would this write change anything",
    // not "are these two numbers close"; it also keeps -Wfloat-equal quiet
    if (beats > 0.0 && ! juce::exactlyEqual (beats, gridBeats))
    {
        gridBeats = beats;
        repaint();
    }
}

void PianoRollComponent::setSnapEnabled (bool shouldSnap)
{
    snapEnabled = shouldSnap;
}

void PianoRollComponent::setDrawsAlongDrags (bool shouldDraw)
{
    if (std::exchange (drawsAlong, shouldDraw) == shouldDraw)
        return;

    // The pitch tool drags for itself.
    if (drawsAlong && tool == Tool::pitch)
        tool = Tool::draw;

    notifyShortcutContext();
}

void PianoRollComponent::setTool (Tool newTool)
{
    // The keys of a keyboard beside a touch screen work its switch. An iPad's
    // mouse always has the draw tool, and Shift for the other.
    if (isTouchUi && newTool != Tool::pitch && tool != Tool::pitch)
    {
        setDrawsAlongDrags (newTool == Tool::draw);
        return;
    }

    if (isTouchUi)
    {
        drawsAlong = false;

        if (newTool == Tool::select)
            newTool = Tool::draw;
    }

    if (tool == newTool)
        return;

    tool = newTool;
    notifyShortcutContext();

    if (isMouseOver (false))
        setMouseCursor (cursorFor (getMouseXYRelative().toFloat(),
                                   juce::ModifierKeys::getCurrentModifiers()));
}

void PianoRollComponent::patternChanged()
{
    carve::perf::Scope perfProbe ("roll.patternChanged");
    // The pattern length drives the component width, so any property change
    // may need a resize. setSize() early-outs when nothing moved, which makes
    // this cheap enough to run for note edits too.
    pruneSelection();
    updateSize();
    triggerAsyncUpdate();   // notifyNotesChanged, coalesced (see onNotesChanged)
    repaint();
}

juce::Viewport* PianoRollComponent::getViewport() const
{
    return findParentComponentOfClass<juce::Viewport>();
}

void PianoRollComponent::setEndRoom (int pixels)
{
    if (std::exchange (endRoom, pixels) != pixels)
        updateSize();
}

void PianoRollComponent::updateSize()
{
    auto width = getKeyboardWidth() + juce::roundToInt (getLengthBeats() * pixelsPerBeat) + endRoom;

    // Zoomed far enough out a short pattern is narrower than the viewport;
    // stay at least as wide as it so the roll's own background, and not the
    // viewport's, fills the window.
    if (auto* viewport = getViewport())
        width = juce::jmax (width, viewport->getMaximumVisibleWidth());

    setSize (width, (highestPitch - lowestPitch + 1) * getRowHeight());
}

double PianoRollComponent::getLengthBeats() const
{
    return pattern ? pattern->getLengthBeats() : defaultLengthBeats;
}

std::vector<model::Note> PianoRollComponent::getNotes() const
{
    return pattern ? pattern->getNotes() : std::vector<model::Note>();
}

double PianoRollComponent::xToBeat (float x) const     { return (x - (float) getKeyboardWidth()) / pixelsPerBeat; }
float PianoRollComponent::beatToX (double beat) const  { return (float) (getKeyboardWidth() + beat * pixelsPerBeat); }

void PianoRollComponent::setPlayheadBeat (std::optional<double> beat)
{
    // Tolerant compare: this arrives on a timer, and repainting the roll for a
    // sub-pixel move would burn paint for nothing while stopped.
    if (playheadBeat.has_value() != beat.has_value()
         || (beat.has_value() && std::abs (*playheadBeat - *beat) > 1.0e-3))
    {
        // Only the columns the line leaves and reaches: this arrives thirty
        // times a second while playing, and repainting the whole roll each
        // time is what made editing during playback lag on the iPad.
        auto column = [this] (const std::optional<double>& b)
        {
            return b ? juce::Rectangle<int> ((int) std::floor (beatToX (*b)) - 2, 0, 5, getHeight())
                     : juce::Rectangle<int>();
        };

        repaint (column (playheadBeat));
        playheadBeat = beat;
        repaint (column (playheadBeat));
    }
}
int PianoRollComponent::yToPitch (float y) const       { return highestPitch - (int) (y / (float) getRowHeight()); }
float PianoRollComponent::pitchToY (int pitch) const   { return (float) ((highestPitch - pitch) * getRowHeight()); }

void PianoRollComponent::setPixelsPerBeat (double newPixelsPerBeat, float anchorX)
{
    newPixelsPerBeat = juce::jlimit (minPixelsPerBeat, maxPixelsPerBeat, newPixelsPerBeat);

    if (std::abs (newPixelsPerBeat - pixelsPerBeat) < 1.0e-6)
        return;

    zoomAroundAnchor (*this, anchorX,
                      [this] (float x) { return xToBeat (x); },
                      [this] (double beat) { return beatToX (beat); },
                      [this, newPixelsPerBeat]
                      {
                          pixelsPerBeat = newPixelsPerBeat;
                          updateSize();
                      });

    // the ruler works in our coordinates, so it has to be told the scale moved
    if (onViewChanged)
        onViewChanged();

    repaint();
}

void PianoRollComponent::zoomBy (double factor)
{
    // No pointer to zoom about, so hold the middle of the visible span still.
    auto anchorX = (float) (getWidth() / 2);

    if (auto* viewport = getViewport())
        anchorX = (float) (viewport->getViewPositionX() + viewport->getViewWidth() / 2);

    setPixelsPerBeat (pixelsPerBeat * factor, anchorX);
}

void PianoRollComponent::setRowZoom (double zoom)
{
    zoom = juce::jlimit (minRowZoom, maxRowZoom, zoom);

    if (std::abs (zoom - rowZoom) < 1.0e-6)
        return;

    // The pitch in the middle of the view stays there, the way a horizontal
    // zoom holds the beat in the middle.
    auto* viewport = getViewport();
    const auto centreY = viewport != nullptr ? (float) (viewport->getViewPositionY() + viewport->getViewHeight() / 2)
                                             : (float) getHeight() / 2.0f;
    const auto centreRows = centreY / (float) getRowHeight();

    rowZoom = zoom;
    updateSize();

    if (viewport != nullptr)
        viewport->setViewPosition (viewport->getViewPositionX(),
                                   juce::roundToInt (centreRows * (float) getRowHeight()) - viewport->getViewHeight() / 2);

    if (onViewChanged)
        onViewChanged();

    repaint();
}

double PianoRollComponent::snapDown (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::floor (beat / gridBeats + 1.0e-9) * gridBeats;
}

double PianoRollComponent::snapUp (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::ceil (beat / gridBeats - 1.0e-9) * gridBeats;
}

// What a move drag snaps to. Nearest rather than down, because a move is
// measured from where the note already is: a note sitting on a grid line --
// which is where nearly every note is -- would otherwise fall a whole
// division the instant the pointer moved one pixel left, while needing a
// full division of travel to move right. Nearest makes the two directions
// alike, and puts half a division of slack around standing still.
double PianoRollComponent::snapNearest (double beat, const juce::ModifierKeys& mods) const
{
    if (! isSnapActive (mods))
        return beat;

    return std::floor (beat / gridBeats + 0.5) * gridBeats;
}

double PianoRollComponent::minLengthBeats (const juce::ModifierKeys& mods) const
{
    return isSnapActive (mods) ? gridBeats : freeMinLengthBeats;
}

juce::Rectangle<float> PianoRollComponent::noteBounds (const model::Note& note) const
{
    return { beatToX (note.getStart()), pitchToY (note.getPitch()),
             (float) (note.getLength() * pixelsPerBeat), (float) getRowHeight() };
}

std::optional<model::Note> PianoRollComponent::noteAt (juce::Point<float> position) const
{
    if (! pattern)
        return std::nullopt;

    // iterate in reverse so the most recently added note wins on overlap
    for (int i = pattern->getNumNotes(); --i >= 0;)
    {
        auto note = pattern->getNote (i);
        if (noteBounds (note).contains (position))
            return note;
    }
    return std::nullopt;
}

bool PianoRollComponent::isOnSelectedNote (juce::Point<float> position) const
{
    for (const auto& state : selectedNotes)
        if (noteBounds (model::Note (state)).expanded (selectedNoteHitSlack).contains (position))
            return true;

    return false;
}

bool PianoRollComponent::isOverResizeZone (const model::Note& note, juce::Point<float> position) const
{
    const auto bounds = noteBounds (note);

    // never let the resize zone swallow a short note whole, or it becomes
    // impossible to drag
    const auto zone = juce::jmin (resizeZoneWidth, bounds.getWidth() * 0.4f);
    return position.x > bounds.getRight() - zone;
}

//==============================================================================
// Quantise

void PianoRollComponent::setQuantiseSettings (double strength, double swing)
{
    quantiseStrength = juce::jlimit (0.0, 1.0, strength);
    quantiseSwing = juce::jlimit (gestures::QuantiseSettings::straightSwing,
                                  gestures::QuantiseSettings::maxSwing, swing);
}

void PianoRollComponent::quantiseNotes()
{
    if (! pattern)
        return;

    // The selection when there is one, the whole pattern when there is not
    // (see the header).
    //
    // Copied out, because every write calls our own listener back
    // synchronously and that rewrites the selection underneath us.
    std::vector<model::Note> notes;

    if (selectedNotes.empty())
        notes = pattern->getNotes();
    else
        for (const auto& state : selectedNotes)
            notes.emplace_back (state);

    if (notes.empty())
        return;

    const gestures::QuantiseSettings settings { gridBeats, quantiseStrength, quantiseSwing };
    const auto patternLength = pattern->getLengthBeats();

    // One transaction for the whole operation, however many notes it moves.
    undoManager.beginNewTransaction();

    for (auto& note : notes)
    {
        const auto start = note.getStart();
        const auto newStart = gestures::quantisedStart (start, note.getLength(), settings,
                                                        patternLength);

        if (! juce::exactlyEqual (newStart, start))
            note.setStart (newStart, &undoManager);
    }
}

//==============================================================================
// Clipboard

bool PianoRollComponent::copySelection() const
{
    const auto text = noteclipboard::encode (selectedNotes);

    if (text.isEmpty())
        return false;

    appclipboard::copyText (text);
    return true;
}

void PianoRollComponent::cutSelection()
{
    // Delete only once the copy is actually on the clipboard, so a cut that
    // could not copy cannot lose the notes.
    if (copySelection())
        deleteSelection();
}

// A keyboard paste lands under the pointer, snapped to the grid, while the
// pointer is over the grid: it is where the user is already looking. The grid
// rather than the bar line: a paste is often a phrase moved a beat or two, and
// rounding that down to the bar put it somewhere it had to be dragged out of
// again. Snap off means exactly the pointer, like every other gesture.
//
// Off the grid it lands on the playhead, as the touch build's paste button
// does (see pasteAtPlayhead) -- and where the playhead is not in this
// pattern, the notes go back exactly where they were copied from.
std::optional<double> PianoRollComponent::getPasteTargetBeat() const
{
    if (! isMouseOver (true))
        return getPlayheadPasteBeat();

    const auto position = getMouseXYRelative().toFloat();

    if (position.x < (float) getKeyboardWidth())
        return getPlayheadPasteBeat();

    // The modifiers as they are now: a paste comes from the keyboard, so there
    // is no mouse event to read them off, but the grid key held while it is
    // pressed should mean what it does everywhere else.
    return pasteBeatAt (position.x, selection::withoutCommandKey (juce::ModifierKeys::getCurrentModifiers()));
}

double PianoRollComponent::pasteBeatAt (float x, const juce::ModifierKeys& mods) const
{
    return noteclipboard::targetBeatAt (xToBeat (x), isSnapActive (mods) ? gridBeats : 0.0);
}

void PianoRollComponent::pasteNotes()
{
    if (! pattern)
        return;

    // Anything that is not ours -- plain text, XML from another program -- is
    // left alone rather than guessed at.
    if (const auto payload = noteclipboard::decode (appclipboard::getText(), clipboardLimits()))
        pastePayload (*payload, getPasteTargetBeat());
}

void PianoRollComponent::pastePayload (const noteclipboard::Payload& payload, std::optional<double> targetBeat)
{
    if (! pattern)
        return;

    undoManager.beginNewTransaction();
    auto pasted = noteclipboard::pasteInto (*pattern, payload, targetBeat, &undoManager);

    // The paste becomes the selection, so it can be dragged somewhere else or
    // deleted again without having to be found first.
    setSelection (std::move (pasted));

    // Another generator's piano roll may well be scrolled to other octaves
    // than the one the notes were copied from.
    revealSelection();
}

bool PianoRollComponent::pasteAtPlayhead()
{
    return pattern && pasteAtPlayheadFrom (appclipboard::getText());
}

bool PianoRollComponent::pasteAtPlayheadFrom (const juce::String& clipboardText)
{
    if (! pattern)
        return false;

    const auto payload = noteclipboard::decode (clipboardText, clipboardLimits());

    if (! payload)
        return false;

    pastePayload (*payload, getPlayheadPasteBeat());
    return true;
}

std::optional<double> PianoRollComponent::getPlayheadPasteBeat() const
{
    if (! playheadBeat)
        return std::nullopt;

    return noteclipboard::targetBeatAt (*playheadBeat,
                                        isSnapActive (selection::withoutCommandKey (juce::ModifierKeys::getCurrentModifiers()))
                                            ? gridBeats : 0.0);
}

void PianoRollComponent::revealSelection()
{
    reveal (getSelectionBounds());
}

void PianoRollComponent::reveal (juce::Rectangle<float> bounds)
{
    auto* viewport = getViewport();

    if (viewport == nullptr || bounds.isEmpty())
        return;

    // Only the pitch axis: a paste lands where it was asked to in time, which
    // is already on screen.
    const auto visible = viewport->getViewArea();

    if (bounds.getY() >= (float) visible.getY() && bounds.getBottom() <= (float) visible.getBottom())
        return;

    const auto centreY = juce::roundToInt (bounds.getCentreY()) - visible.getHeight() / 2;
    viewport->setViewPosition (visible.getX(), juce::jmax (0, centreY));
}

} // namespace carve::app
