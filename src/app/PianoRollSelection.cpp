// The selection: picking notes, moving, duplicating, resizing and deleting
// them, the touch build's handles, the rubber band, and the velocity and
// controller lanes that edit them.

#include "PianoRollComponent.h"
#include "NoteGestures.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace carve::app
{

//==============================================================================
// Selection (UI state only)

bool PianoRollComponent::isSelected (const juce::ValueTree& note) const
{
    return std::find (selectedNotes.begin(), selectedNotes.end(), note) != selectedNotes.end();
}

void PianoRollComponent::selectNote (const model::Note& note, bool extend)
{
    if (! extend)
    {
        if (isSelected (note.state))
            return;   // keep a multi-selection intact when re-clicking part of it
        selectedNotes.clear();
    }
    else if (isSelected (note.state))
    {
        std::erase (selectedNotes, note.state);
        notifyShortcutContext();
        repaint();
        return;
    }

    selectedNotes.push_back (note.state);
    notifyShortcutContext();
    repaint();
}

void PianoRollComponent::setSelection (std::vector<juce::ValueTree> newSelection)
{
    if (newSelection == selectedNotes)
        return;

    selectedNotes = std::move (newSelection);
    notifyShortcutContext();
    repaint();
}

void PianoRollComponent::clearSelection()
{
    setSelection ({});
}

void PianoRollComponent::selectAllNotes()
{
    if (! pattern)
        return;

    std::vector<juce::ValueTree> all;

    for (const auto& note : pattern->getNotes())
        all.push_back (note.state);

    setSelection (std::move (all));
}

void PianoRollComponent::pruneSelection()
{
    // Notes removed - by us, by undo, or by a pattern reload - leave detached
    // trees behind; drop anything that is no longer part of the pattern.
    const auto sizeBefore = selectedNotes.size();

    if (pattern)
    {
        const auto patternState = pattern->state;
        std::erase_if (selectedNotes, [&] (const juce::ValueTree& note)
        {
            return ! note.isAChildOf (patternState);
        });
    }
    else
    {
        selectedNotes.clear();
    }

    if (selectedNotes.size() != sizeBefore)
        notifyShortcutContext();
}

void PianoRollComponent::beginSelectionDrag()
{
    // Snapshot where the selection started, so every move during the drag is
    // measured from the beginning of the gesture rather than from the last
    // event; that is what keeps the set's shape while it is dragged.
    dragOriginStarts.clear();
    dragOriginPitches.clear();

    for (const auto& state : selectedNotes)
    {
        const model::Note note (state);
        dragOriginStarts.push_back (note.getStart());
        dragOriginPitches.push_back (note.getPitch());
    }

    if (draggedNote)
    {
        dragAnchorOriginStart = draggedNote->getStart();
        dragAnchorOriginPitch = draggedNote->getPitch();
        dragLastPitch = dragAnchorOriginPitch;
    }
}

void PianoRollComponent::dragSelectionTo (double anchorStart, int anchorPitch)
{
    if (! pattern || selectedNotes.empty() || selectedNotes.size() != dragOriginStarts.size())
        return;

    // Every write calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy for the whole gesture.
    const auto notes = selectedNotes;

    // Where the gesture started, which is what it is clamped against: the
    // selection keeps its shape when it runs into an end of the pattern or of
    // the keyboard, instead of collapsing onto the boundary.
    std::vector<gestures::NoteSpan> origins;
    origins.reserve (notes.size());

    for (size_t i = 0; i < notes.size(); ++i)
        origins.push_back ({ dragOriginStarts[i], model::Note (notes[i]).getLength(),
                             dragOriginPitches[i] });

    const auto bounds = gestures::boundsOf (origins);

    const auto deltaBeats = gestures::clampMoveBeats (bounds, pattern->getLengthBeats(),
                                                      anchorStart - dragAnchorOriginStart);
    const auto deltaPitch = gestures::clampMovePitch (bounds, { lowestPitch, highestPitch },
                                                      anchorPitch - dragAnchorOriginPitch);

    for (size_t i = 0; i < notes.size(); ++i)
    {
        model::Note note (notes[i]);
        const auto start = dragOriginStarts[i] + deltaBeats;
        const auto pitch = dragOriginPitches[i] + deltaPitch;

        // Only write when the result actually moved: every property change
        // triggers a full resync, and a drag produces a lot of events.
        if (! juce::exactlyEqual (start, note.getStart()))
            note.setStart (start, &undoManager);

        if (pitch != note.getPitch())
            note.setPitch (pitch, &undoManager);
    }

    // Preview only when the grabbed note actually lands on a new row, so that
    // dragging along a row does not machine-gun the same pitch.
    const auto anchorNewPitch = dragAnchorOriginPitch + deltaPitch;

    if (anchorNewPitch != dragLastPitch)
    {
        dragLastPitch = anchorNewPitch;
        previewNote (anchorNewPitch, draggedNote ? draggedNote->getVelocity() : defaultNoteVelocity);
    }
}

bool PianoRollComponent::duplicateSelectionForDrag()
{
    if (! pattern || selectedNotes.empty())
        return false;

    // Every addNote calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy.
    const auto originals = selectedNotes;
    const auto anchorState = draggedNote ? draggedNote->state : juce::ValueTree();

    std::vector<juce::ValueTree> copies;
    copies.reserve (originals.size());

    for (const auto& state : originals)
    {
        const model::Note note (state);
        auto copy = pattern->addNote (note.getStart(), note.getLength(),
                                      note.getPitch(), note.getVelocity(), &undoManager);
        copy.copyExtrasFrom (state, &undoManager);   // a copy sings the same word, rolls the same roll

        // The copy of the note the pointer grabbed carries the drag from here,
        // so the block keeps moving relative to where it was picked up.
        if (state == anchorState)
            draggedNote = copy;

        copies.push_back (copy.state);
    }

    // The copies are what is being dragged, and what stays selected at the end
    // -- the originals are left exactly where they were.
    setSelection (std::move (copies));
    beginSelectionDrag();
    return true;
}

void PianoRollComponent::syncDragDuplicate (const juce::ModifierKeys& mods)
{
    if (! pattern || dragMode != DragMode::move || selectedNotes.size() != dragOriginStarts.size())
        return;

    const bool wantCopies = isDuplicateModifier (mods);

    if (wantCopies && originCopies.empty())
    {
        // Copies go where the drag began, not where the notes are now, so the
        // originals appear to have stayed put and the dragged ones to be new
        // -- the same picture a copy held from the press gives.
        const auto notes = selectedNotes;

        for (size_t i = 0; i < notes.size(); ++i)
        {
            const model::Note note (notes[i]);
            auto copy = pattern->addNote (dragOriginStarts[i], note.getLength(),
                                          dragOriginPitches[i], note.getVelocity(), &undoManager);
            copy.copyExtrasFrom (notes[i], &undoManager);
            originCopies.push_back (copy.state);
        }
    }
    else if (! wantCopies && ! originCopies.empty())
    {
        // Let go of the key before the mouse: back to a plain move.
        for (const auto& state : originCopies)
            pattern->removeNote (model::Note (state), &undoManager);

        originCopies.clear();
    }
}

void PianoRollComponent::resizeSelectionBy (double deltaBeats, const juce::ModifierKeys& mods)
{
    if (! pattern || resizeTargets.size() != resizeOriginLengths.size())
        return;

    // Every write calls back into patternChanged(), which rewrites
    // selectedNotes, so work from our own copy for the whole gesture.
    const auto targets = resizeTargets;
    const auto minLength = minLengthBeats (mods);

    for (size_t i = 0; i < targets.size(); ++i)
    {
        model::Note note (targets[i]);

        // The same change for every note rather than the same length: a
        // chord whose notes were voiced to different lengths should keep
        // that voicing when the whole thing is stretched, and a selection
        // resized to one length is only a drag away for anyone who wants it.
        //
        // Clamped per note rather than once against the grabbed one: the
        // selection can reach further into the pattern than the note under the
        // pointer, and a note may not run off the end of it.
        const auto maxLength = juce::jmax (minLength, pattern->getLengthBeats() - note.getStart());
        const auto clamped = juce::jlimit (minLength, maxLength, resizeOriginLengths[i] + deltaBeats);

        // Only write when the result actually changed: every property change
        // triggers a full resync, and a drag produces a lot of events.
        if (! juce::exactlyEqual (clamped, note.getLength()))
            note.setLength (clamped, &undoManager);
    }
}

void PianoRollComponent::deleteSelection()
{
    if (! pattern || selectedNotes.empty())
        return;

    // Each removal calls back into patternChanged(), which drops the note from
    // selectedNotes, so iterate a copy rather than the live vector.
    const auto notes = selectedNotes;

    undoManager.beginNewTransaction();

    for (const auto& state : notes)
        pattern->removeNote (model::Note (state), &undoManager);

    clearSelection();
}

std::vector<juce::ValueTree> PianoRollComponent::notesToTranspose() const
{
    if (! pattern || showsDrumRows() || dragMode != DragMode::none)
        return {};

    if (! selectedNotes.empty())
        return selectedNotes;

    std::vector<juce::ValueTree> all;

    for (const auto& note : pattern->getNotes())
        all.push_back (note.state);

    return all;
}

PianoRollComponent::TransposeTarget PianoRollComponent::getTransposeTarget() const
{
    const auto notes = notesToTranspose();

    if (notes.empty())
        return {};

    TransposeTarget target { (int) notes.size(), ! selectedNotes.empty(), highestPitch, lowestPitch, pattern->state };

    for (const auto& state : notes)
    {
        const auto pitch = model::Note (state).getPitch();
        target.lowestPitch = std::min (target.lowestPitch, pitch);
        target.highestPitch = std::max (target.highestPitch, pitch);
    }

    return target;
}

bool PianoRollComponent::transpose (int semitones)
{
    const auto target = getTransposeTarget();

    if (target.numNotes == 0 || target.lowestPitch + semitones < lowestPitch || target.highestPitch + semitones > highestPitch)
        return false;

    if (semitones == 0)
        return true;

    // A copy: every write comes back through patternChanged(), which rewrites
    // the selection.
    const auto notes = notesToTranspose();
    undoManager.beginNewTransaction();

    for (const auto& state : notes)
    {
        model::Note note (state);
        note.setPitch (note.getPitch() + semitones, &undoManager);
    }

    reveal (boundsOf (notes));
    return true;
}

juce::Rectangle<float> PianoRollComponent::getSelectionBounds() const
{
    return boundsOf (selectedNotes);
}

juce::Rectangle<float> PianoRollComponent::boundsOf (const std::vector<juce::ValueTree>& notes) const
{
    juce::Rectangle<float> bounds;

    for (const auto& state : notes)
    {
        const auto b = noteBounds (model::Note (state));
        bounds = bounds.isEmpty() ? b : bounds.getUnion (b);
    }

    return bounds;
}

void PianoRollComponent::beginHandleGesture()
{
    if (! pattern || selectedNotes.empty())
        return;

    undoManager.beginNewTransaction();

    // The earliest note anchors the move, the way the note under the pointer
    // anchors a drag in the roll: it is the one that lands on the grid.
    auto anchor = selectedNotes.front();

    for (const auto& state : selectedNotes)
        if (model::Note (state).getStart() < model::Note (anchor).getStart())
            anchor = state;

    draggedNote = model::Note (anchor);
    handleGestureStretched = false;
    beginSelectionDrag();

    resizeTargets = selectedNotes;
    resizeOriginLengths.clear();

    for (const auto& state : resizeTargets)
        resizeOriginLengths.push_back (model::Note (state).getLength());
}

void PianoRollComponent::moveSelectionBy (double deltaBeats, int deltaPitch)
{
    if (! draggedNote)
        return;

    dragSelectionTo (snapNearest (dragAnchorOriginStart + deltaBeats, {}),
                     dragAnchorOriginPitch + (showsDrumRows() ? 0 : deltaPitch));
}

void PianoRollComponent::stretchSelectionBy (double deltaBeats)
{
    if (isSnapActive ({}) && gridBeats > 0.0)
        deltaBeats = std::round (deltaBeats / gridBeats) * gridBeats;

    resizeSelectionBy (deltaBeats, {});
    handleGestureStretched = true;
}

void PianoRollComponent::endHandleGesture()
{
    // A stretch from the note bar sets the length new notes are drawn at,
    // as a resize drag on the note's edge does: the anchor's, which is the
    // note a move lands on the grid.
    if (handleGestureStretched && draggedNote)
        lastNoteLength = draggedNote->getLength();

    handleGestureStretched = false;
    draggedNote.reset();
    resizeTargets.clear();
    resizeOriginLengths.clear();
}

void PianoRollComponent::duplicateSelection()
{
    if (! pattern || selectedNotes.empty())
        return;

    const auto originals = selectedNotes;
    double first = std::numeric_limits<double>::max(), end = 0.0;

    for (const auto& state : originals)
    {
        const model::Note note (state);
        first = juce::jmin (first, note.getStart());
        end = juce::jmax (end, note.getStart() + note.getLength());
    }

    // The copy starts where the selection ends, moved on to the next grid line
    // so that a phrase drawn on the grid stays on it.
    auto offset = end - first;

    if (snapEnabled && gridBeats > 0.0)
        offset = std::ceil (offset / gridBeats - 1.0e-6) * gridBeats;

    if (offset <= 0.0)
        return;

    const auto patternLength = pattern->getLengthBeats();
    std::vector<juce::ValueTree> copies;

    undoManager.beginNewTransaction();

    for (const auto& state : originals)
    {
        const model::Note note (state);
        const auto start = note.getStart() + offset;

        if (start >= patternLength - 1.0e-9)
            continue;

        const auto length = juce::jmin (note.getLength(), patternLength - start);
        auto copy = pattern->addNote (start, length, note.getPitch(), note.getVelocity(), &undoManager);
        copy.copyExtrasFrom (state, &undoManager);
        copies.push_back (copy.state);
    }

    if (! copies.empty())
        setSelection (std::move (copies));
}

void PianoRollComponent::updateRubberBand (juce::Point<float> position)
{
    rubberBand = juce::Rectangle<float> (rubberBandAnchor, position);

    // Straight along a row is how a finger picks what is in it, and a band of
    // no height meets nothing.
    if (fingerDoes != Does::nothing)
        rubberBand = rubberBand.expanded (0.5f);

    if (! pattern)
        return;

    // Selection is UI state, so recomputing it from scratch on every move is
    // free: no model write, no resync.
    auto newSelection = rubberBandBaseSelection;

    for (const auto& note : pattern->getNotes())
        if (noteBounds (note).intersects (rubberBand)
             && std::find (newSelection.begin(), newSelection.end(), note.state) == newSelection.end())
            newSelection.push_back (note.state);

    setSelection (std::move (newSelection));
    repaint();   // the band itself moved even when the selection did not
}

//==============================================================================
// Velocity

bool PianoRollComponent::isVelocityEditable (const model::Note& note) const
{
    // See the header: a selection narrows the lane to it, no selection leaves
    // the lane open to everything under the pointer.
    return selectedNotes.empty() || isSelected (note.state);
}

void PianoRollComponent::beginLaneGesture (lanes::Kind kind)
{
    undoManager.beginNewTransaction();

    laneGestureKind = kind;
    velocityOriginNotes = selectedNotes;
    velocityOrigins.clear();

    if (lanes::isPerNote (kind))
        for (const auto& state : velocityOriginNotes)
            velocityOrigins.push_back (lanes::valueOf (kind, model::Note (state)));
}

void PianoRollComponent::offsetSelectionLaneValue (int delta)
{
    // The selection this gesture began on is the one it moves. Anything that
    // changed it under the drag -- an undo, a pattern reload -- ends the
    // gesture rather than having it write to notes the user never aimed at.
    if (! pattern || ! lanes::isPerNote (laneGestureKind)
         || velocityOriginNotes.empty() || velocityOriginNotes != selectedNotes)
        return;

    // Every write calls back into patternChanged(), so work from our own copy.
    // setValue writes only what changed: every property change triggers a
    // full resync, and a drag produces a lot of events.
    const auto notes = velocityOriginNotes;

    for (size_t i = 0; i < notes.size(); ++i)
        lanes::setValue (laneGestureKind, model::Note (notes[i]), velocityOrigins[i] + delta, &undoManager);
}

void PianoRollComponent::setNoteLaneValue (const model::Note& note, int value)
{
    // Clamped to the kind's range by setValue. For velocity the floor is 1,
    // not 0: velocity 0 is a note-off in MIDI, so a bar dragged all the way
    // down has to mean "as quiet as it goes" rather than "silently gone".
    if (lanes::isPerNote (laneGestureKind))
        lanes::setValue (laneGestureKind, model::Note (note.state), value, &undoManager);
}

std::vector<model::Pattern::ControllerPoint> PianoRollComponent::getControllerPoints (model::Pattern::Controller controller) const
{
    return pattern ? pattern->getControllerPoints (controller) : std::vector<model::Pattern::ControllerPoint>();
}

void PianoRollComponent::drawControllerStroke (model::Pattern::Controller controller, double fromBeat, float fromValue,
                                               double toBeat, float toValue)
{
    if (! pattern)
        return;

    if (fromBeat > toBeat)
    {
        std::swap (fromBeat, toBeat);
        std::swap (fromValue, toValue);
    }

    const auto length = pattern->getLengthBeats();
    fromBeat = juce::jlimit (0.0, length, fromBeat);
    toBeat = juce::jlimit (0.0, length, toBeat);

    // A point every 1/32 of a beat along the stroke: the curve is drawn by
    // hand, and points much closer than the sync's own steps add nothing.
    constexpr double spacing = 1.0 / 32.0;
    std::vector<model::Pattern::ControllerPoint> points;

    auto valueAt = [&] (double beat)
    {
        const auto span = toBeat - fromBeat;
        return span > 0.0 ? fromValue + (toValue - fromValue) * (float) ((beat - fromBeat) / span) : toValue;
    };

    points.push_back ({ fromBeat, valueAt (fromBeat) });

    for (auto beat = std::floor (fromBeat / spacing + 1.0) * spacing; beat < toBeat - 1.0e-9; beat += spacing)
        points.push_back ({ beat, valueAt (beat) });

    if (toBeat > fromBeat)
        points.push_back ({ toBeat, toValue });

    pattern->replaceControllerPoints (controller, fromBeat, toBeat, points, &undoManager);
}

void PianoRollComponent::eraseControllerStroke (model::Pattern::Controller controller, double fromBeat, double toBeat)
{
    if (pattern)
        pattern->removeControllerPoints (controller, fromBeat, toBeat, &undoManager);
}

} // namespace carve::app
