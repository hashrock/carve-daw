// The mouse and keys in the piano roll: drawing, erasing, playing the
// keyboard, dragging notes and their edges, wheel and pinch zoom, cancelling
// a gesture and the shortcuts.

#include "PianoRollComponent.h"
#include "AppClipboard.h"
#include "Shortcuts.h"
#include "base/PerfProbe.h"

#include <cmath>
#include <utility>

namespace carve::app
{

void PianoRollComponent::updateCursor (const juce::MouseEvent& e)
{
    setMouseCursor (cursorFor (e.position, e.mods));
}

void PianoRollComponent::modifierKeysChanged (const juce::ModifierKeys& modifiers)
{
    // holding alt turns the pointer into the erase cursor without moving the
    // mouse, so react to the modifier itself as well as to mouseMove
    if (dragMode == DragMode::none && isMouseOver (false))
        setMouseCursor (cursorFor (getMouseXYRelative().toFloat(), modifiers));

    // A move in progress becomes a copy the moment the key goes down, not on
    // the next mouse movement -- the copies should appear under a still hand.
    if (dragMode == DragMode::move && ! pendingDuplicate)
        syncDragDuplicate (modifiers);

    // alt and cmd change what the next drag will do, and the help bar says so
    notifyShortcutContext();
}

void PianoRollComponent::mouseMove (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    updateCursor (e);
}

void PianoRollComponent::mouseWheelMove (const juce::MouseEvent& e,
                                         const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCommandDown())
    {
        setPixelsPerBeat (pixelsPerBeat * std::pow (2.0, (double) wheel.deltaY * 1.5), e.position.x);
        return;
    }

    // Everything else belongs to the viewport: plain scrolling pans the roll,
    // and a shifted or horizontal wheel pans it in time.
    Component::mouseWheelMove (e, wheel);
}

// A trackpad pinch zooms in time about the pointer, as Cmd+scroll does.
void PianoRollComponent::mouseMagnify (const juce::MouseEvent& e, float scaleFactor)
{
    setPixelsPerBeat (pixelsPerBeat * (double) scaleFactor, e.position.x);
}

void PianoRollComponent::eraseAt (juce::Point<float> position)
{
    if (! pattern)
        return;

    // notes may overlap, so keep going until the cursor is over empty grid;
    // bounded by the note count so a stuck removal cannot hang the UI
    for (int guard = pattern->getNumNotes(); --guard >= 0;)
    {
        auto note = noteAt (position);
        if (! note)
            break;

        pattern->removeNote (*note, &undoManager);
    }
}

void PianoRollComponent::eraseAlong (juce::Point<float> from, juce::Point<float> to)
{
    // Sample along the segment rather than only at the end points: mouse
    // events arrive far apart during a fast sweep, and a note is only 12px
    // tall, so testing the end point alone would skip whole rows.
    const auto distance = from.getDistanceFrom (to);
    const int steps = juce::jlimit (1, 64, (int) std::ceil (distance / 4.0f));

    for (int i = 1; i <= steps; ++i)
        eraseAt (from + (to - from) * ((float) i / (float) steps));
}

void PianoRollComponent::playKeyAt (float y)
{
    const auto pitch = juce::jlimit (lowestPitch, highestPitch, yToPitch (y));

    // Once per key: a press, or a drag reaching a new one. A drag along one
    // key would otherwise retrigger it on every pixel.
    if (pitch == lastKeyPlayed)
        return;

    lastKeyPlayed = pitch;

    // Outside a kit's lanes there is nothing to hear.
    if (showsDrumRows() && drumMap.find (pitch) == drumMap.end())
        return;

    previewNote (pitch, defaultNoteVelocity);
}

// The sung line, wherever the pitch tool is; notes on the grid are fingerIsOn's.
bool PianoRollComponent::startsDrawing (const juce::MouseEvent& e) const
{
    return pattern && e.position.x >= (float) getKeyboardWidth() && ! isEraseGesture (e.mods)
           && singsPitch() && getEffectiveTool (e.mods) == Tool::pitch;
}

//==============================================================================
// One finger on the grid (FingerEdit.h)

std::optional<model::Note> PianoRollComponent::noteUnderFinger (juce::Point<float> position) const
{
    for (const auto& state : selectedNotes)
        if (const model::Note note (state); noteBounds (note).contains (position))
            return note;

    if (const auto note = noteAt (position); note || ! pattern)
        return note;

    for (const auto& note : pattern->getNotes())
        if (! isSelected (note.state) && fingerreach::isJustBeside (noteBounds (note), position))
            return note;

    return std::nullopt;
}

std::optional<model::Note> PianoRollComponent::noteWithGrip() const
{
    std::optional<model::Note> last;

    for (const auto& state : selectedNotes)
        if (const model::Note note (state); ! last || note.getStart() + note.getLength() > last->getStart() + last->getLength())
            last = note;

    return last;
}

FingerEditor::Place PianoRollComponent::placeUnderFinger (juce::Point<float> position) const
{
    if (const auto note = noteWithGrip(); note && fingerreach::gripBeside (noteBounds (*note)).contains (position))
        return { On::grip, note->state };

    const auto note = noteUnderFinger (position);

    if (note && isSelected (note->state))
        return { On::selected, note->state };

    for (const auto& state : selectedNotes)
        if (fingerreach::around (noteBounds (model::Note (state))).contains (position))
            return { On::selected, state };

    return note ? Place { On::item, note->state } : Place {};
}

std::optional<model::Note> PianoRollComponent::noteToHold (juce::Point<float> position) const
{
    if (const auto note = noteUnderFinger (position))
        return note;

    const auto place = placeUnderFinger (position);
    return place.item.isValid() ? std::optional (model::Note (place.item)) : std::nullopt;
}

FingerEditor::Edges PianoRollComponent::edgesFor (Does does) const
{
    const auto* viewport = getViewport();

    if (viewport == nullptr || (does != Does::move && does != Does::stretch && does != Does::band))
        return {};

    const auto view = viewport->getViewArea();
    return { localAreaToGlobal (view.withLeft (juce::jmax (view.getX(), getKeyboardWidth()))), does != Does::stretch };
}

std::optional<FingerEditor::Place> PianoRollComponent::fingerIsOn (const juce::MouseEvent& e) const
{
    if (! pattern || e.position.x < (float) getKeyboardWidth() || isEraseGesture (e.mods)
        || (singsPitch() && tool == Tool::pitch))
        return std::nullopt;

    return placeUnderFinger (e.position);
}

void PianoRollComponent::setFingerDoes (Does does)
{
    fingerDoes = does;

    if (does == Does::nothing)
    {
        selectionBeforeHold.reset();
        heldCell = {};
        repaint();
    }
}

void PianoRollComponent::fingerHeld (const juce::MouseEvent& press)
{
    selectionBeforeHold = selectedNotes;

    if (const auto note = noteToHold (press.position))
    {
        selectionIsJustDrawn = false;
        selectNote (*note, false);
        return;
    }

    const auto start = std::floor (xToBeat (press.position.x) / gridBeats + 1.0e-9) * gridBeats;
    heldCell = { beatToX (start), pitchToY (yToPitch (press.position.y)), (float) (gridBeats * pixelsPerBeat), (float) getRowHeight() };
    repaint();
}

void PianoRollComponent::fingerHoldTakenBack()
{
    if (auto before = std::exchange (selectionBeforeHold, std::nullopt))
    {
        setSelection (std::move (*before));
        pruneSelection();
    }

    heldCell = {};
    repaint();
}

void PianoRollComponent::fingerMenu (const juce::MouseEvent& press)
{
    selectionBeforeHold.reset();
    heldCell = {};
    repaint();

    const auto area = juce::Rectangle<int> (1, 1).withPosition (press.getScreenPosition());

    if (noteToHold (press.position))
        showNoteMenu (area);
    else
        showGridMenu (pasteBeatAt (press.position.x, {}), area);
}

void PianoRollComponent::showNoteMenu (juce::Rectangle<int> screenArea)
{
    enum { lyricId = 1, copyId, cutId, duplicateId, rangeId, deleteId };

    juce::PopupMenu menu;

    if (showsLyrics && selectedNotes.size() == 1)
    {
        menu.addItem (lyricId, TRANS ("Type a Lyric"));
        menu.addSeparator();
    }

    menu.addItem (copyId, TRANS ("Copy"));
    menu.addItem (cutId, TRANS ("Cut"));
    menu.addItem (duplicateId, TRANS ("Duplicate"));
    menu.addItem (rangeId, TRANS ("Select a Range from Here"));
    menu.addSeparator();
    menu.addItem (deleteId, TRANS ("Delete"));

    showFingerMenu (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                    [safe = juce::Component::SafePointer (this)] (int result)
    {
        // An undo may have taken the notes while the menu was up.
        if (safe == nullptr || safe->selectedNotes.empty())
            return;

        switch (result)
        {
            case lyricId:      safe->beginLyricEdit (model::Note (safe->selectedNotes.front())); break;
            case copyId:       safe->copySelection(); break;
            case cutId:        safe->cutSelection(); break;
            case duplicateId:  safe->duplicateSelection(); break;
            case deleteId:     safe->deleteSelection(); break;

            case rangeId:
                safe->twoFingerScroll.pickRangeNext();
                safe->tellFinger (TRANS ("Drag across what to select"));
                break;

            default: break;
        }
    });
}

void PianoRollComponent::showGridMenu (double beat, juce::Rectangle<int> screenArea)
{
    enum { pasteId = 1, selectAllId };

    // Paste is always offered: iOS asks the user before it lets an app look
    // at what is on the clipboard, which is no way to open a menu.
    juce::PopupMenu menu;
    menu.addItem (pasteId, TRANS ("Paste"));
    menu.addItem (selectAllId, TRANS ("Select All"), pattern && pattern->getNumNotes() > 0);

    showFingerMenu (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                    [safe = juce::Component::SafePointer (this), beat] (int result)
    {
        if (safe == nullptr || ! safe->pattern)
            return;

        if (result == selectAllId)
            safe->selectAllNotes();

        if (result != pasteId)
            return;

        if (const auto payload = noteclipboard::decode (appclipboard::getText(), safe->clipboardLimits()))
            safe->pastePayload (*payload, beat);
        else
            safe->tellFinger (TRANS ("Nothing to paste: copy notes first"));
    });
}

void PianoRollComponent::drawNotesAlong (juce::Point<float> from, juce::Point<float> to)
{
    // Every cell on the way, however far apart the events are.
    const auto cell = juce::jmin ((float) (gridBeats * pixelsPerBeat), (float) getRowHeight());
    const int steps = juce::jlimit (1, 512, (int) std::ceil (from.getDistanceFrom (to) / juce::jmax (1.0f, cell * 0.5f)));

    for (int i = 0; i <= steps; ++i)
    {
        const auto at = from + (to - from) * ((float) i / (float) steps);
        const auto pitch = yToPitch (at.y);
        const auto start = std::floor (xToBeat (at.x) / gridBeats + 1.0e-9) * gridBeats;
        const auto length = juce::jmin (gridBeats, pattern->getLengthBeats() - start);

        if (start < 0.0 || length < freeMinLengthBeats || pitch < lowestPitch || pitch > highestPitch)
            continue;

        bool taken = false;

        for (const auto& note : pattern->getNotes())
            taken = taken || (note.getPitch() == pitch && note.getStart() < start + length - 1.0e-9
                              && note.getStart() + note.getLength() > start + 1.0e-9);

        if (taken)
            continue;

        auto drawn = selectedNotes;
        addNote (start, length, pitch);
        drawn.push_back (draggedNote->state);
        setSelection (std::move (drawn));
        selectionIsJustDrawn = true;
    }
}

//==============================================================================

void PianoRollComponent::mouseDown (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDown (e, getViewport(), [this, &e] { cancelGesture (e); }))
        return;

    // Its own transaction even where the press goes on to change nothing, so
    // that taking the gesture back can never reach the one before it.
    if (isTouchUi || fingerDoes != Does::nothing)
        undoManager.beginNewTransaction();

    selectionAtPress = selectionBeforeHold.value_or (selectedNotes);
    wasJustDrawnAtPress = selectionIsJustDrawn;

    // The key names play their note, as a keyboard would: the quickest way to
    // find which lane of a kit is the snare without writing a note to hear it.
    if (e.position.x < (float) getKeyboardWidth())
    {
        if (! e.mods.isPopupMenu())
        {
            dragMode = DragMode::keyboard;
            lastKeyPlayed = -1;   // a second press on the same key plays it again
            playKeyAt (e.position.y);
        }
        return;
    }

    if (! pattern)
        return;

    grabKeyboardFocus();   // the tool keys and Backspace are ours once the roll is clicked

    // One transaction per gesture: everything mouseDrag does afterwards is
    // appended to it, so a whole move or erase sweep undoes in a single step.
    undoManager.beginNewTransaction();

    // The pitch tool draws the sung line wherever the pointer goes, over
    // notes or not; a right drag puts it back to the singer's own.
    if (singsPitch() && getEffectiveTool (e.mods) == Tool::pitch)
    {
        dragMode = DragMode::pitch;
        pitchResetting = isEraseGesture (e.mods);
        lastPitchPosition = e.position;
        drawPitchStroke (e.position, e.position);
        return;
    }

    // A right click on a note that is part of the selection takes the whole
    // selection away. Sweeping notes out one by one is what the erase gesture
    // below is for; once a set has been picked out deliberately, "delete this"
    // is the only thing a right click on it can mean.
    //
    // Tested against the selection with some slack rather than with noteAt:
    // the exact test made this a coin toss. A press a pixel off a selected
    // note -- on its outline, in the gap between rows -- fell through to the
    // eraser, and the eraser then took out the one note under the pointer
    // (there, or a pixel later, when the secondary click jittered) and left
    // the rest selected. The outline is what the user is aiming at, so it
    // counts. Nor does an unselected note lying over a selected one get in
    // the way, as it did with noteAt: the selection is what is asked about.
    if (isEraseGesture (e.mods) && isOnSelectedNote (e.position))
    {
        deleteSelection();
        updateCursor (e);
        return;
    }

    if (isEraseGesture (e.mods))
    {
        dragMode = DragMode::erase;
        lastErasePosition = e.position;
        eraseAt (e.position);
        updateCursor (e);
        return;
    }

    const bool byFinger = fingerDoes != Does::nothing;

    // Over notes or not: a finger drawing puts one in the cells that have
    // none, and one picking a range starts it anywhere.
    if (fingerDoes == Does::draw)
    {
        clearSelection();
        dragMode = DragMode::drawAlong;
        lastDrawPosition = e.position;
        drawNotesAlong (e.position, e.position);
        return;
    }

    const auto fingerNote = [&]() -> std::optional<model::Note>
    {
        if (fingerDoes == Does::tap)
            return noteUnderFinger (e.position);

        const auto place = placeUnderFinger (e.position);
        return place.item.isValid() ? std::optional (model::Note (place.item)) : std::nullopt;
    };

    if (auto note = byFinger ? fingerNote() : noteAt (e.position); note && fingerDoes != Does::band)
    {
        if (byFinger)
            selectionIsJustDrawn = false;

        // Resizing is about the one note under the pointer, so it neither
        // reads nor changes the selection.
        if (byFinger ? fingerDoes == Does::stretch : isOverResizeZone (*note, e.position))
        {
            draggedNote = note;
            dragMode = DragMode::resize;

            // A finger has hold of the grip, past the edge.
            grabOffsetBeats = byFinger ? xToBeat (e.position.x) - note->getStart() - note->getLength() : 0.0;

            // Dragging the edge of a note that is part of the selection sets
            // the length of the whole selection: giving a chord's notes the
            // same length one at a time is exactly the tedium a selection is
            // for. A note outside the selection is still only itself, which is
            // what keeps a quick resize from disturbing what is selected.
            resizeTargets = isSelected (note->state) && selectedNotes.size() > 1
                                ? selectedNotes
                                : std::vector<juce::ValueTree> { note->state };

            // The drag measures from the first of these. A mouse's is left at
            // whichever was selected first, as it has been; the grip is on the
            // last to end, and has to stay under the finger.
            if (byFinger)
                if (const auto grabbed = std::find (resizeTargets.begin(), resizeTargets.end(), note->state); grabbed != resizeTargets.end())
                    std::iter_swap (resizeTargets.begin(), grabbed);

            resizeOriginLengths.clear();

            for (const auto& state : resizeTargets)
                resizeOriginLengths.push_back (model::Note (state).getLength());

            previewNote (note->getPitch(), note->getVelocity());
            updateCursor (e);
            return;
        }

        // Cmd on a note is two gestures at once, and which one it is only
        // becomes clear when the mouse either moves or does not: a drag from
        // here duplicates the selection and moves the copy, a click alone is
        // the selection toggle it has always been. So arm both and let
        // mouseDrag/mouseUp decide.
        //
        // Whichever tool is up. Drawing a part is exactly when copying the bar
        // just drawn is worth having, and reaching for the select tool first
        // is the interruption Shift-to-select exists to avoid.
        if (isDuplicateModifier (e.mods))
        {
            pendingDuplicate = true;

            // Only a note that was already selected has a toggle to hold back;
            // adding an unselected one to the selection is what a duplicate
            // drag needs anyway, so that half happens now.
            if (isSelected (note->state))
                pendingToggleNote = note;
            else
                selectNote (*note, true);
        }
        else
        {
            selectNote (*note, selection::isExtendModifier (e.mods));

            // Cmd-clicking a note that was selected takes it back out again,
            // and then there is nothing under the pointer left to drag.
            if (! isSelected (note->state))
            {
                dragMode = DragMode::none;
                updateCursor (e);
                return;
            }
        }

        draggedNote = note;
        previewNote (note->getPitch(), note->getVelocity());

        // Remember where inside the note it was grabbed, in both axes, so
        // the note keeps its position under the cursor for the whole drag
        // instead of snapping its centre to the pointer.
        dragMode = DragMode::move;
        grabOffsetBeats = xToBeat (e.position.x) - note->getStart();
        dragStartPosition = e.position;
        beginSelectionDrag();
        updateCursor (e);
        return;
    }

    if (getEffectiveTool (e.mods) == Tool::select)
    {
        // Empty grid with the select tool: rubber band. Cmd adds to what is
        // already selected, so the band starts from the current selection
        // rather than replacing it. Shift does not: holding it is what asked
        // for the select tool in the first place, so it cannot also mean
        // "add", and a shift-band from the draw tool has to be able to start a
        // fresh selection.
        if (! selection::isRubberBandExtendModifier (e.mods))
            clearSelection();

        dragMode = DragMode::rubberBand;
        rubberBandAnchor = e.position;
        rubberBand = {};
        rubberBandBaseSelection = selectedNotes;
        updateCursor (e);
        return;
    }

    // With anything but the note just drawn selected, a tap beside it is a
    // finger letting go.
    if (byFinger && ! selectedNotes.empty() && ! selectionIsJustDrawn)
    {
        clearSelection();
        return;
    }

    addNoteAt (e.position, e.mods);

    dragMode = DragMode::move;
    grabOffsetBeats = xToBeat (e.position.x) - draggedNote->getStart();
    dragStartPosition = e.position;
    beginSelectionDrag();
    updateCursor (e);
}

void PianoRollComponent::addNoteAt (juce::Point<float> position, const juce::ModifierKeys& mods)
{
    const auto minLength = minLengthBeats (mods);
    const auto maxStart = juce::jmax (0.0, pattern->getLengthBeats() - minLength);
    const auto start = juce::jlimit (0.0, maxStart, snapDown (xToBeat (position.x), mods));
    const auto pitch = juce::jlimit (lowestPitch, highestPitch, yToPitch (position.y));
    const auto length = juce::jmax (minLength,
                                    juce::jmin (lastNoteLength, pattern->getLengthBeats() - start));

    addNote (start, length, pitch);

    // The new note becomes the selection, so that the drag that follows moves
    // only it and Backspace takes it away again.
    setSelection ({ draggedNote->state });
    selectionIsJustDrawn = true;
}

void PianoRollComponent::addNote (double start, double length, int pitch)
{
    draggedNote = pattern->addNote (start, length, pitch, defaultNoteVelocity, &undoManager);

    // A slicer's play modes are not carried: what the play-mode bar set was
    // for the notes selected then, and a new note plays forward, untuned.

    if (showsTechniquesFlag)
    {
        draggedNote->setTechnique (techniqueBrush, &undoManager);
        draggedNote->setSlideLength (slideLengthBrush, &undoManager);
        draggedNote->setSlideOut (slideOutBrush, &undoManager);
    }
    previewNote (pitch, defaultNoteVelocity);
}

void PianoRollComponent::mouseDoubleClick (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);

    // The first of two taps put the note there, or was on another.
    if (! twoFingerScroll.isDoubleTap())
        return;

    // Only a clean double click: this arrives after its second release, and
    // that press may have gone on to draw a rubber band.
    if (! pattern || e.mods.isPopupMenu() || e.mouseWasDraggedSinceMouseDown()
         || e.position.x < (float) getKeyboardWidth())
        return;

    if (auto note = noteAt (e.position))
    {
        if (showsLyrics)
            beginLyricEdit (*note);

        return;
    }

    // With the select tool up a click on empty grid means nothing but "let
    // go", so a double click is free to add the one note that was missing
    // without a trip to the draw tool. The tool itself, not one held down over
    // the draw tool, where a click already adds.
    if (tool != Tool::select || isEraseGesture (e.mods))
        return;

    undoManager.beginNewTransaction();
    addNoteAt (e.position, e.mods);
    draggedNote.reset();
    updateCursor (e);
}

void PianoRollComponent::mouseDrag (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    carve::perf::interval ("roll.dragGap");
    carve::perf::Scope perfProbe ("roll.drag");
    if (twoFingerScroll.mouseDrag (e, getViewport()))
        return;

    // Running a finger down the keys plays each one it reaches.
    if (dragMode == DragMode::keyboard)
    {
        playKeyAt (e.position.y);
        return;
    }

    if (! pattern)
        return;

    if (dragMode == DragMode::pitch)
    {
        drawPitchStroke (lastPitchPosition, e.position);
        lastPitchPosition = e.position;
        return;
    }

    if (dragMode == DragMode::erase)
    {
        // A press that has not yet travelled past JUCE's drag threshold is
        // still a click as far as the user is concerned: the pixel or two a
        // trackpad's secondary click drifts must not sweep the eraser across
        // a neighbouring note that was never aimed at.
        if (! e.mouseWasDraggedSinceMouseDown())
            return;

        eraseAlong (lastErasePosition, e.position);
        lastErasePosition = e.position;
        return;
    }

    if (dragMode == DragMode::rubberBand)
    {
        updateRubberBand (e.position);
        return;
    }

    if (dragMode == DragMode::drawAlong)
    {
        drawNotesAlong (lastDrawPosition, e.position);
        lastDrawPosition = e.position;
        return;
    }

    if (! draggedNote)
        return;

    if (dragMode == DragMode::move)
    {
        // The press armed a duplicate and the mouse has now moved, so this is
        // one. Done once, on the first drag event: from here it is an ordinary
        // move of the copies.
        if (pendingDuplicate)
        {
            pendingDuplicate = false;
            pendingToggleNote.reset();
            duplicateSelectionForDrag();
        }
        else
        {
            // The modifier can also arrive (or go) once the drag is under way.
            syncDragDuplicate (e.mods);
        }

        // The row moves on how far the pointer has travelled since the press,
        // rounded to the nearest row -- not on which row the pointer is over.
        // The latter changes the moment the pointer crosses a row line, so a
        // note grabbed near the top of its row jumped to the next one after a
        // pixel of movement; this way it takes half a row either way.
        const auto rowsMoved = (int) std::lround ((dragStartPosition.y - e.position.y)
                                                      / (float) getRowHeight());

        dragSelectionTo (snapNearest (xToBeat (e.position.x) - grabOffsetBeats, e.mods),
                         dragAnchorOriginPitch + rowsMoved);
    }
    else if (dragMode == DragMode::resize && ! resizeOriginLengths.empty())
    {
        // The pointer sets the length of the note it grabbed; the rest of the
        // selection changes by the same amount, not to the same edge or the
        // same length, so a resize keeps the shape of what was selected.
        const auto wanted = xToBeat (e.position.x) - grabOffsetBeats - draggedNote->getStart();

        // The grip starts out at the edge itself, so it takes half a step
        // either way; a pointer is inside the note, and what it is in counts.
        const auto grabbedLength = fingerDoes == Does::stretch ? snapNearest (wanted, e.mods) : snapUp (wanted, e.mods);
        resizeSelectionBy (grabbedLength - resizeOriginLengths.front(), e.mods);
    }
}

void PianoRollComponent::cancelGesture (const juce::MouseEvent& e)
{
    // Whatever the first finger drew, moved or erased goes back, and the
    // drag is wound up as if the finger had lifted without meaning anything.
    pendingToggleNote.reset();
    dragMode = DragMode::none;
    undoManager.undoCurrentTransactionOnly();
    setSelection (std::exchange (selectionAtPress, {}));
    selectionIsJustDrawn = wasJustDrawnAtPress;
    pruneSelection();
    mouseUp (e);
}

bool PianoRollComponent::cancelDrag()
{
    if (dragMode == DragMode::none)
        return false;

    twoFingerScroll.editCalledOff();

    // The band only ever changed the selection, so it is the selection that
    // goes back; every other drag wrote to the pattern inside the transaction
    // its press opened, and taking that back puts the notes where they were.
    if (dragMode == DragMode::rubberBand)
        setSelection (rubberBandBaseSelection);
    else
        undoManager.undoCurrentTransactionOnly();

    // As mouseUp winds a drag up, but without what a release means: no
    // toggle for an armed Cmd click, no length remembered from a resize.
    pendingDuplicate = false;
    pendingToggleNote.reset();
    originCopies.clear();
    dragMode = DragMode::none;
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    resizeTargets.clear();
    resizeOriginLengths.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    pruneSelection();
    repaint();
    return true;
}

bool PianoRollComponent::nudgeSelection (double deltaBeats, int deltaPitch)
{
    // Not in the middle of a drag: the drag owns the selection's position.
    if (! pattern || selectedNotes.empty() || dragMode != DragMode::none)
        return false;

    nudgeTransactions.begin (undoManager, juce::Time::getMillisecondCounter());

    // The drag's own machinery, anchored on the earliest note: the same
    // clamping, so a chord keeps its shape at the ends of the pattern and of
    // the keyboard, and the same preview of the new pitch.
    auto anchor = selectedNotes.front();

    for (const auto& state : selectedNotes)
        if (model::Note (state).getStart() < model::Note (anchor).getStart())
            anchor = state;

    draggedNote = model::Note (anchor);
    beginSelectionDrag();
    dragSelectionTo (dragAnchorOriginStart + deltaBeats, dragAnchorOriginPitch + deltaPitch);
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    return true;
}

void PianoRollComponent::mouseUp (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseUp (e, getViewport()))
        return;

    if (draggedNote && dragMode == DragMode::resize)
        lastNoteLength = draggedNote->getLength();

    // Drawn back to nothing everywhere: no curve at all, rather than one
    // that says nothing.
    if (dragMode == DragMode::pitch && pattern)
        pattern->removeControllerIfResting (model::Pattern::Controller::singPitch, &undoManager);

    // An armed duplicate that never became a drag was a plain Cmd click, and
    // those toggle the note out of the selection.
    if (pendingToggleNote)
        selectNote (*pendingToggleNote, true);

    pendingDuplicate = false;
    pendingToggleNote.reset();
    originCopies.clear();   // they stay in the pattern; only the handle on them goes

    dragMode = DragMode::none;
    draggedNote.reset();
    dragOriginStarts.clear();
    dragOriginPitches.clear();
    resizeTargets.clear();
    resizeOriginLengths.clear();
    rubberBand = {};
    rubberBandBaseSelection.clear();
    updateCursor (e);
    repaint();
}

bool PianoRollComponent::keyPressed (const juce::KeyPress& key)
{
    // Esc takes back the drag under way; with none, it lets go of the
    // selection. With neither it is not ours.
    if (key == juce::KeyPress::escapeKey)
    {
        if (cancelDrag())
            return true;

        if (selectedNotes.empty())
            return false;

        clearSelection();
        return true;
    }

    // The arrows move the selection: up and down a semitone (an octave with
    // Shift), left and right a grid step. A drum pattern's rows are
    // instruments rather than pitches, so there up and down would change the
    // drum; they are left to scroll, as with nothing selected.
    {
        const auto keyCode = key.getKeyCode();
        const auto mods = key.getModifiers();
        const bool vertical = keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey;
        const bool horizontal = keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey;
        const bool plain = ! mods.isCommandDown() && ! mods.isCtrlDown() && ! mods.isAltDown();

        if (plain && vertical && ! showsDrumRows())
        {
            const int semitones = mods.isShiftDown() ? 12 : 1;
            return nudgeSelection (0.0, keyCode == juce::KeyPress::upKey ? semitones : -semitones);
        }

        if (plain && horizontal && ! mods.isShiftDown() && gridBeats > 0.0)
            return nudgeSelection (keyCode == juce::KeyPress::rightKey ? gridBeats : -gridBeats, 0);
    }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        deleteSelection();
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::drawTool))
    {
        setTool (Tool::draw);
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::selectTool))
    {
        setTool (Tool::select);
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::pitchTool) && singsPitch())
    {
        setTool (Tool::pitch);
        return true;
    }

    if (key == juce::KeyPress ('c', juce::ModifierKeys::commandModifier, 0))
    {
        copySelection();
        return true;
    }

    if (key == juce::KeyPress ('x', juce::ModifierKeys::commandModifier, 0))
    {
        cutSelection();
        return true;
    }

    if (key == juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0))
    {
        pasteNotes();
        return true;
    }

    // Cmd+D duplicates what is selected, as it does in the playlist. With
    // nothing selected it is not ours: it bubbles up to MainComponent, which
    // clones the pattern the roll is showing, as it always did.
    if (shortcuts::matches (key, shortcuts::Command::duplicate) && ! selectedNotes.empty())
    {
        duplicateSelection();
        return true;
    }

    // Ctrl as well as Cmd, for hands that learned it on a PC: Ctrl+A has no
    // other meaning here, unlike the other Cmd shortcuts.
    if (key == juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0)
         || key == juce::KeyPress ('a', juce::ModifierKeys::ctrlModifier, 0))
    {
        selectAllNotes();
        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::lyrics) && showsLyrics)
    {
        if (onLyricsRequested)
            onLyricsRequested();

        return true;
    }

    if (shortcuts::matches (key, shortcuts::Command::quantise))
    {
        // Repeats whatever the panel was last left on, so that the panel is
        // opened once to dial a feel in and then stays shut.
        quantiseNotes();
        return true;
    }

    if (const bool in = shortcuts::matches (key, shortcuts::Command::zoomIn);
        in || shortcuts::matches (key, shortcuts::Command::zoomOut))
    {
        zoomBy (in ? 1.5 : 1.0 / 1.5);
        return true;
    }

    // MainComponent owns Space and Cmd+Z / Shift+Cmd+Z globally: let everything
    // else bubble up through the window to it.
    return false;
}

} // namespace carve::app
