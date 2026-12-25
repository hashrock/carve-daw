// The playlist's drags: what a press on the grid, the ruler or the marker
// lane starts, what moving the pointer with the button held does to it, and
// what letting go (or Esc) finishes. Each kind of drag keeps its own state in
// one of the structs PlaylistComponent.h declares next to `drag`, so this file
// reads one gesture at a time; drawing them stays in PlaylistPaint.cpp.

#include "PlaylistComponent.h"
#include "LongPress.h"
#include "Shortcuts.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace carve::app
{

//==============================================================================
// The touch bar's handles

void PlaylistComponent::beginLengthGesture()
{
    // The clip that ends last is the one the handle holds, as the edge a
    // mouse would grab. A pattern clip's handle resizes the pattern itself,
    // as the grip on its edge does without ⌘: the bars it lasts are the
    // pattern's, and every clip playing it at full length follows (see
    // patternLengthFollowers). Other clips take the same length as the
    // grabbed one, kind by kind (see trimSelectionTo).
    lengthGesture.reset();
    toldBlocked = false;

    juce::ValueTree grabbed;
    double end = 0.0;

    for (const auto& state : selectedClips)
        if (const auto placement = placementFor (state);
            placement && (! grabbed.isValid() || placement->getEnd() > end))
        {
            grabbed = state;
            end = placement->getEnd();
        }

    if (! grabbed.isValid())
        return;

    undoManager.beginNewTransaction();

    if (grabbed.hasType (model::ids::CLIP))
    {
        const model::PlaylistClip clip (grabbed);

        if (auto generator = song.findGenerator (clip.getGeneratorId()))
            if (auto pattern = generator->findPattern (clip.getPatternId()))
            {
                lengthGesture = LengthGesture { end, PatternLengthDrag { grabbed, patternLengthFollowers (*generator, *pattern), end,
                                                                          pattern->getLengthBeats() } };
                return;
            }
    }

    TrimDrag trim { grabbed, {}, end };

    for (const auto& state : selectedClips)
        if (state.getType() == grabbed.getType())
            trim.targets.push_back (state);

    lengthGesture = LengthGesture { end, std::move (trim) };
}

void PlaylistComponent::dragLengthBy (float pixels)
{
    if (! lengthGesture)
        return;

    // The same snapping the edge drag does, kind by kind.
    const auto beat = lengthGesture->end + (double) pixels / pixelsPerBeat;

    if (auto* pattern = std::get_if<PatternLengthDrag> (&lengthGesture->edge))
    {
        const auto start = (double) pattern->clip[model::ids::start];
        dragPatternLengthTo (*pattern, std::max (nearestBar (beat), start + barLengthAt (start)));
        return;
    }

    auto& trim = std::get<TrimDrag> (lengthGesture->edge);
    const auto start = (double) trim.clip[model::ids::start];
    const auto end = snapsToBars (trim.clip) ? std::max (nearestBar (beat), start + barLengthAt (start))
                                             : std::max (nearestFine (beat), start + fineStep());
    trimSelectionTo (trim, end);
    tellIfBlocked (trim.clip, end);
}

void PlaylistComponent::endLengthGesture()
{
    lengthGesture.reset();
    updateClipBar();
}

// The duplicate pad dragged rather than tapped: the ⌘-drag of a mouse, with
// the pad standing in for the clip under the pointer. The selection is moved
// by the drag, and copies are put down where it started as soon as it has
// cleared that place (see syncDragDuplicate), so the clips left behind are
// the copies and the ones under the finger are the selection.
void PlaylistComponent::beginDuplicateDrag()
{
    if (selectedClips.empty())
        return;

    // The earliest clip anchors the move: it is the one that lands on the grid.
    std::optional<double> anchor;
    MoveDrag move;

    for (const auto& state : selectedClips)
        if (auto placement = placementFor (state))
        {
            move.originStarts.push_back (placement->start);
            anchor = anchor ? std::min (*anchor, placement->start) : placement->start;
        }

    if (! anchor || move.originStarts.size() != selectedClips.size())
        return;

    undoManager.beginNewTransaction();
    move.anchorOriginStart = *anchor;
    move.lastStart = *anchor;
    move.fine = std::none_of (selectedClips.begin(), selectedClips.end(), snapsToBars);
    drag = std::move (move);
}

void PlaylistComponent::dragDuplicateBy (float pixels)
{
    auto* move = dragAs<MoveDrag>();

    if (move == nullptr)
        return;

    const auto target = move->anchorOriginStart + (double) pixels / pixelsPerBeat;
    const auto mods = juce::ModifierKeys (juce::ModifierKeys::commandModifier);

    if (dragSelectionTo (*move, move->fine ? nearestFine (target) : nearestBar (target), mods))
        syncDragDuplicate (*move, mods);
}

void PlaylistComponent::endDuplicateDrag()
{
    if (dragAs<MoveDrag>() == nullptr)
        return;

    // The copies stay in the song; only the handle on them goes.
    drag = {};
    updateClipBar();
}

//==============================================================================
// Rows

void PlaylistComponent::beginRowDrag (const model::Generator& generator, juce::Point<float> position)
{
    drag = RowDrag { generator.getId(), -1, position.y };
}

void PlaylistComponent::dragRowTo (RowDrag& row, const juce::MouseEvent& e)
{
    // A few pixels of slack, so a click -- or the first half of a double
    // click, which opens the generator -- is never taken for a move.
    if (row.gap < 0 && std::abs (e.getDistanceFromDragStartY()) < 4)
        return;

    // Past the top or bottom of what is on screen, the rows scroll to follow,
    // a little further each time the pointer moves.
    if (auto* viewport = getViewport())
    {
        const auto view = viewport->getViewArea();
        const auto top = (float) (view.getY() + headerHeight());
        const auto bottom = (float) view.getBottom();
        constexpr float edge = 16.0f;
        int by = 0;

        if (e.position.y < top + edge)
            by = -(int) std::ceil ((top + edge - e.position.y) * 0.5f);
        else if (e.position.y > bottom - edge)
            by = (int) std::ceil ((e.position.y - (bottom - edge)) * 0.5f);

        if (by != 0)
            viewport->setViewPosition (view.getX(), std::max (0, view.getY() + by));
    }

    row.y = e.position.y;
    row.gap = rowGapAt (e.position.y);
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    repaint();
}

void PlaylistComponent::dropRow()
{
    const auto* row = dragAs<RowDrag>();

    if (row == nullptr)
        return;

    const auto gap = row->gap;
    const auto id = row->generatorId;

    drag = {};
    repaint();

    if (gap < 0)
        return;

    for (int from = 0; from < song.getNumGenerators(); ++from)
    {
        const auto generator = song.getGenerator (from);

        if (generator.getId() != id)
            continue;

        // Its own transaction, so ⌘Z puts the row back in one step and the
        // move never joins whatever the press before it did.
        undoManager.beginNewTransaction();
        song.moveGenerator (generator, indexForGap (from, gap), &undoManager);
        return;
    }
}

//==============================================================================
// Clip edges

void PlaylistComponent::trimSelectionTo (TrimDrag& trim, double targetEnd)
{
    if (! trim.clip.isValid())
        return;

    // The pointer sets the length of the clip it grabbed; the rest of the
    // selection takes the same length, not the same edge, so a trim does not
    // line every clip's end up on one beat. The same rule as resizing notes.
    const auto grabbedStart = (double) trim.clip[model::ids::start];
    const auto length = std::max (0.0, targetEnd - grabbedStart);

    if (std::abs (grabbedStart + length - trim.lastEnd) < beatTolerance)
        return;   // still inside the beat we last wrote: no model write, no resync

    trim.lastEnd = grabbedStart + length;

    // Every write calls back into refresh(), which rewrites selectedClips, so
    // work from our own copy for the whole gesture.
    const auto targets = trim.targets;

    for (const auto& state : targets)
    {
        if (state.hasType (model::ids::VISUALCLIP))
        {
            model::VisualClip clip (state);
            auto generator = song.findGenerator (clip.getGeneratorId());

            if (generator && length > 0.0
                    && isRangeFree (*generator, clip.getStart(), length, false, state)
                    && std::abs (clip.getLength() - length) > beatTolerance)
                clip.setLength (length, &undoManager);

            continue;
        }

        if (state.hasType (model::ids::CLIP))
        {
            model::PlaylistClip clip (state);
            auto generator = song.findGenerator (clip.getGeneratorId());

            if (! generator || length <= 0.0
                    || ! isRangeFree (*generator, clip.getStart(), length, false, state))
                continue;

            const auto current = placementFor (state);

            if (! current || std::abs (current->length - length) > beatTolerance)
                clip.setLength (length, &undoManager);

            continue;
        }

        model::AudioClip clip (state);
        auto generator = song.findGenerator (clip.getGeneratorId());

        // Growing a clip over its neighbour would hide it, so refuse rather
        // than overlap -- the same rule painting follows. Per clip: the one
        // that has room grows even when another in the selection has none.
        if (! generator || ! isRangeFree (*generator, clip.getStart(), length, false, state))
            continue;

        // The grid trims in beats but the clip is measured in seconds, so
        // convert through the tempo the clip actually plays through.
        const auto seconds = song.secondsFromBeats (clip.getStart() + length)
                                 - song.secondsFromBeats (clip.getStart());

        if (std::abs (seconds - clip.getLengthSeconds()) > 1.0e-9)
            clip.setLengthSeconds (seconds, &undoManager);
    }
}

void PlaylistComponent::dragPatternLengthTo (PatternLengthDrag& edge, double targetEnd)
{
    if (! edge.clip.isValid())
        return;

    const model::PlaylistClip grabbed (edge.clip);
    const auto length = targetEnd - grabbed.getStart();

    if (std::abs (grabbed.getStart() + length - edge.lastEnd) < beatTolerance)
        return;   // same bar as last time: no write, no resync

    auto generator = song.findGenerator (grabbed.getGeneratorId());
    if (! generator)
        return;

    auto pattern = generator->findPattern (grabbed.getPatternId());
    if (! pattern)
        return;

    // The grabbed clip follows whatever length it had: dragging its edge is
    // saying "this is how long the pattern is", so it ends where it was let go.
    auto followers = edge.followers;
    if (std::find (followers.begin(), followers.end(), edge.clip) == followers.end())
        followers.push_back (edge.clip);

    if (edge.cutsOthersAt)
    {
        // Before anything is written: the clip under the finger has to fit.
        if (! isRangeFree (*generator, grabbed.getStart(), length, false, edge.clip))
        {
            tellIfBlocked (edge.clip, targetEnd);
            return;
        }

        followers = cutFollowersWithoutRoom (*generator, edge, grabbed.getOffset() + length);
        followers.push_back (edge.clip);
    }

    if (resizePattern (*generator, *pattern, grabbed.getOffset() + length, followers))
        edge.lastEnd = grabbed.getStart() + length;
}

std::vector<juce::ValueTree> PlaylistComponent::cutFollowersWithoutRoom (const model::Generator& generator, const PatternLengthDrag& edge,
                                                                         double newLength)
{
    std::vector<juce::ValueTree> withRoom;

    for (const auto& state : edge.followers)
    {
        if (state == edge.clip)
            continue;

        model::PlaylistClip clip (state);

        if (isRangeFree (generator, clip.getStart(), clip.getPlayedLength (newLength), false, state))
            withRoom.push_back (state);
        else
            clip.setLength (clip.getPlayedLength (*edge.cutsOthersAt), &undoManager);
    }

    return withRoom;
}

void PlaylistComponent::tellIfBlocked (const juce::ValueTree& clip, double wantedEnd)
{
    const auto placement = placementFor (clip);

    if (toldBlocked || ! placement || wantedEnd <= placement->getEnd() + beatTolerance)
        return;

    toldBlocked = true;
    tellFinger (TRANS ("No room to make it longer: another clip is in the way"));
}

//==============================================================================
// Moving and duplicating the selection

bool PlaylistComponent::dragSelectionTo (MoveDrag& move, double targetStart, const juce::ModifierKeys& mods)
{
    if (selectedClips.empty() || selectedClips.size() != move.originStarts.size()
            || std::abs (targetStart - move.lastStart) < beatTolerance)
        return false;   // nothing to write: a drag inside the same bar must not resync the Edit

    // Every model write calls back into refresh(), which rewrites
    // selectedClips, so hold our own copy for the duration.
    const auto clips = selectedClips;

    // Never let the leftmost clip run off the front of the song.
    const auto minOrigin = *std::min_element (move.originStarts.begin(), move.originStarts.end());
    const auto delta = std::max (targetStart - move.anchorOriginStart, -minOrigin);

    // A duplicate drag whose copies are still to be put down has to keep the
    // origin slots clear for them: see syncDragDuplicate.
    const bool keepOriginFree = selection::isDuplicateModifier (mods) && move.originCopies.empty();

    // All-or-nothing: if any clip would land on top of an unselected one, the
    // whole gesture stays where it is rather than half-moving the selection.
    for (size_t i = 0; i < clips.size(); ++i)
    {
        auto placement = placementFor (clips[i]);
        auto generator = song.findGenerator (clips[i][model::ids::generatorId].toString());

        if (! placement || ! generator)
            return false;

        const auto start = move.originStarts[i] + delta;

        if (! isRangeFree (*generator, start, placement->length, true))
            return false;

        if (! keepOriginFree)
            continue;

        for (size_t j = 0; j < clips.size(); ++j)
        {
            auto origin = placementFor (clips[j]);

            if (! origin || clips[j][model::ids::generatorId] != clips[i][model::ids::generatorId])
                continue;

            if (start < move.originStarts[j] + origin->length - beatTolerance
                    && move.originStarts[j] < start + placement->length - beatTolerance)
                return false;
        }
    }

    for (size_t i = 0; i < clips.size(); ++i)
        setPlacementStart (clips[i], move.originStarts[i] + delta);

    move.lastStart = move.anchorOriginStart + delta;
    return true;
}

void PlaylistComponent::syncDragDuplicate (MoveDrag& move, const juce::ModifierKeys& mods)
{
    if (selectedClips.size() != move.originStarts.size())
        return;

    const bool wantCopies = selection::isDuplicateModifier (mods);

    if (wantCopies && move.originCopies.empty())
    {
        // Copies go where the drag began, not where the clips are now, so the
        // originals appear to have stayed put and the dragged ones to be new.
        // Clips never stack, so this waits until every origin slot is clear --
        // of the moved selection above all, which is still sitting in them
        // until the drag has carried it a full length away.
        const auto clips = selectedClips;

        for (size_t i = 0; i < clips.size(); ++i)
        {
            auto placement = placementFor (clips[i]);
            auto generator = song.findGenerator (clips[i][model::ids::generatorId].toString());

            if (! placement || ! generator
                    || ! isRangeFree (*generator, move.originStarts[i], placement->length))
                return;
        }

        for (size_t i = 0; i < clips.size(); ++i)
            if (auto copy = copyPlacement (clips[i], move.originStarts[i]); copy.isValid())
                move.originCopies.push_back (copy);
    }
    else if (! wantCopies && ! move.originCopies.empty())
    {
        // Let go of the key before the mouse: back to a plain move.
        for (const auto& state : move.originCopies)
            removePlacement (state);

        move.originCopies.clear();
    }
}

bool PlaylistComponent::nudgeSelection (int direction)
{
    if (selectedClips.empty() || isDragging())
        return false;

    // The earliest clip is the one a bar is measured from, as the grabbed clip
    // is in a drag: a bar after the one it starts in, or the bar before. A
    // move of its own, never the drag: there is none under way, and a nudge
    // has no copies to put down.
    MoveDrag move;

    for (const auto& state : selectedClips)
        if (auto placement = placementFor (state))
            move.originStarts.push_back (placement->start);

    if (move.originStarts.size() != selectedClips.size())
        return true;

    const auto anchor = *std::min_element (move.originStarts.begin(), move.originStarts.end());
    const auto barStart = snapToBar (anchor + beatTolerance);
    const auto delta = direction > 0 ? nextBarAfter (barStart) - barStart
                                     : -barLengthAt (std::max (0.0, barStart - beatTolerance));

    nudgeTransactions.begin (undoManager, juce::Time::getMillisecondCounter());

    move.anchorOriginStart = anchor;
    move.lastStart = anchor;
    dragSelectionTo (move, anchor + delta, {});
    return true;
}

//==============================================================================
// The ruler, the tempo lane and the automation lanes

void PlaylistComponent::dragLoopTo (LoopDrag& loop, double beat)
{
    // Loop edges land on the nearest bar, not the one before, so the range
    // follows the pointer in both directions.
    const auto snapped = nearestBar (beat);
    const auto start = std::min (loop.anchorBeats, snapped);
    const auto end = std::max (loop.anchorBeats, snapped);

    if (end - start < beatTolerance)
        return;   // still in the bar the drag started in: no range yet

    loop.moved = true;

    if (song.hasLoopRange()
            && std::abs (start - song.getLoopStart()) < beatTolerance
            && std::abs (end - song.getLoopEnd()) < beatTolerance)
        return;

    song.setLoopRange (start, end, &undoManager);
}

void PlaylistComponent::dragMarkerTo (MarkerDrag& marker, double beat)
{
    if (! marker.marker.isValid())
        return;

    const bool tempo = marker.marker.hasType (model::ids::TEMPO);

    // A tempo change lands on the nearest beat, the same coarseness an audio
    // trim uses: fine enough to put one anywhere the grid means anything, and
    // coarse enough that a drag writes once per beat rather than once per
    // pixel. A time signature change lands on the nearest bar line of the song
    // as it would be without this change in it -- the bars it defines itself
    // travel with it, so measuring against those would let it end up between
    // the bar lines everything else is drawn on.
    const auto target = tempo ? std::max (0.0, std::round (beat))
                              : nearestBar (std::max (0.0, beat), marker.marker);

    // hasChangeAt as well as setStartBeat's own refusal, because this is what
    // stops lastBeat from advancing past a beat the drag never reached.
    if (std::abs (target - marker.lastBeat) < model::sameBeatTolerance
         || hasChangeAt (tempo, target, marker.marker))
        return;   // nothing to write, or another change already owns that beat

    marker.lastBeat = target;

    // Held by value: the write calls back into refresh() synchronously.
    const auto state = marker.marker;

    if (tempo)
        model::TempoChange (state).setStartBeat (target, &undoManager);
    else
        model::TimeSigChange (state).setStartBeat (target, &undoManager);
}

void PlaylistComponent::dragAutoPointTo (AutoPointDrag& held, juce::Point<float> position,
                                         const juce::ModifierKeys& mods)
{
    if (! held.point.isValid())
        return;

    const auto curveArea = automationCurveBounds (held.row);
    if (curveArea.isEmpty())
        return;

    // Beats land on the fine grid the clips use -- a beat, or half or a
    // quarter of one as the zoom allows -- so a filter sweep can open on the
    // last sixteenth before a drop; Alt frees it entirely. A drag still writes
    // only when the beat changes. The value is never snapped; the mapping clamps it to the
    // parameter's range instead.
    const auto beat = nearestFree (xToBeat (position.x), mods);
    const auto value = laneYToValue (position.y, held.info, curveArea);

    model::AutomationPoint point (held.point);

    if (std::abs (beat - held.lastBeat) > beatTolerance)
    {
        point.setBeat (beat, &undoManager);
        held.lastBeat = beat;
    }

    const auto valueTolerance = 1.0e-4f * std::abs (held.info.maxValue - held.info.minValue);

    if (std::abs (value - held.lastValue) > valueTolerance)
    {
        point.setValue (value, &undoManager);
        held.lastValue = value;
    }
}

void PlaylistComponent::updateRubberBand (RubberBandDrag& band, juce::Point<float> position)
{
    band.band = juce::Rectangle<float> (band.anchor, position);

    // Selection is UI state, so recomputing it from scratch on every move is
    // free: no model write, no resync.
    auto newSelection = band.baseSelection;

    for (int row = 0; row < song.getNumGenerators(); ++row)
    {
        for (const auto& placement : placementsFor (song.getGenerator (row)))
        {
            if (! slotBounds (row, placement.start, placement.length).intersects (band.band))
                continue;

            if (std::find (newSelection.begin(), newSelection.end(), placement.state) == newSelection.end())
                newSelection.push_back (placement.state);
        }
    }

    selectedClips = std::move (newSelection);
    selectionChanged();
    repaint();   // the band itself moved even when the selection did not
}

//==============================================================================
// Press, drag, release

void PlaylistComponent::modifierKeysChanged (const juce::ModifierKeys& mods)
{
    // So that holding Ctrl (a right click, on the Mac) shows the erase cursor
    // without moving the mouse.
    if (mouseIsOver)
        setMouseCursor (cursorFor (lastMousePosition, mods));

    // A move in progress becomes a copy the moment the key goes down, not on
    // the next mouse movement -- the copies should appear under a still hand.
    if (auto* move = dragAs<MoveDrag>())
        syncDragDuplicate (*move, mods);

    // Alt, ⌘ and ⇧ all change the next drag, so the help bar has to follow
    // the key. This is called for every modifier; the entries only change for
    // the ones that matter, and updateShortcutHelp stays quiet for the rest.
    updateShortcutHelp();
}

// The same questions mouseDown asks, in its order: a clip or a flipbook on
// empty ground, or a point in an automation lane.
bool PlaylistComponent::startsDrawing (const juce::MouseEvent& e) const
{
    if (rackMode || selection::isEraseGesture (e.mods) || headerBounds().contains (e.position)
        || inLabelBand (e.position) || rowButtonAt (e.position) >= 0)
        return false;

    if (const int laneRow = laneRowAt (e.position.y); laneRow >= 0)
        return ! laneSelectorBounds (laneRow).contains (e.position) && ! autoPointAt (laneRow, e.position)
               && ! isNearCurveSegment (laneRow, e.position);

    return false;   // the rows' clips are fingerIsOn's
}

//==============================================================================
// One finger on the rows (FingerEdit.h)

std::optional<FingerEditor::Place> PlaylistComponent::fingerIsOn (const juce::MouseEvent& e) const
{
    if (rackMode || selection::isEraseGesture (e.mods) || headerBounds().contains (e.position)
        || inLabelBand (e.position) || rowButtonAt (e.position) >= 0 || laneRowAt (e.position.y) >= 0)
        return std::nullopt;

    return placeUnderFinger (e.position);
}

juce::ValueTree PlaylistComponent::clipUnderFinger (juce::Point<float> position) const
{
    const int row = clipRowAt (position.y);

    if (row < 0 || row >= song.getNumGenerators())
        return {};

    const auto generator = song.getGenerator (row);

    if (const auto placement = placementAt (generator, xToBeat (position.x)))
        return placement->state;

    for (const auto& placement : placementsFor (generator))
        if (! isSelected (placement.state)
            && fingerreach::isJustBeside (slotBounds (row, placement.start, placement.length), position))
            return placement.state;

    return {};
}

int PlaylistComponent::rowOf (const juce::ValueTree& clip) const
{
    for (int row = 0; row < song.getNumGenerators(); ++row)
        if (song.getGenerator (row).getId() == clip[model::ids::generatorId].toString())
            return row;

    return -1;
}

std::optional<juce::Rectangle<float>> PlaylistComponent::fingerGripClip (juce::ValueTree* itself) const
{
    std::optional<juce::Rectangle<float>> last;

    for (const auto& state : selectedClips)
        if (const int row = rowOf (state); row >= 0)
            if (const auto bounds = boundsForClip (row, state); bounds && (! last || bounds->getRight() > last->getRight()))
            {
                last = bounds;

                if (itself != nullptr)
                    *itself = state;
            }

    return last;
}

FingerEditor::Place PlaylistComponent::placeUnderFinger (juce::Point<float> position) const
{
    juce::ValueTree gripped;

    if (const auto bounds = fingerGripClip (&gripped); bounds && fingerreach::gripBeside (*bounds).contains (position))
        return { On::grip, gripped };

    const auto clip = clipUnderFinger (position);

    if (clip.isValid() && isSelected (clip))
        return { On::selected, clip };

    for (const auto& state : selectedClips)
        if (const int row = rowOf (state); row >= 0)
            if (const auto bounds = boundsForClip (row, state); bounds && fingerreach::around (*bounds).contains (position))
                return { On::selected, state };

    return clip.isValid() ? Place { On::item, clip } : Place {};
}

juce::ValueTree PlaylistComponent::clipToHold (juce::Point<float> position) const
{
    if (const auto clip = clipUnderFinger (position); clip.isValid())
        return clip;

    return placeUnderFinger (position).item;
}

FingerEditor::Edges PlaylistComponent::edgesFor (Does does) const
{
    const auto* viewport = getViewport();

    if (viewport == nullptr || (does != Does::move && does != Does::stretch && does != Does::band))
        return {};

    // Beside the rows' names and under the ruler, which stay where they are.
    // A clip stays in its row, so only a range goes up and down.
    const auto view = viewport->getViewArea().withTrimmedTop (headerHeight()).withTrimmedLeft (labelColumnWidth());
    return { localAreaToGlobal (view), does == Does::band };
}

void PlaylistComponent::setFingerDoes (Does does)
{
    fingerDoes = does;

    if (does != Does::nothing)
        return;

    // A finger that has lifted is over nothing.
    mouseIsOver = false;
    hoverClip = {};
    selectionBeforeHold.reset();
    heldBar = {};
    repaint();
}

void PlaylistComponent::fingerHeld (const juce::MouseEvent& press)
{
    selectionBeforeHold = selectedClips;

    if (const auto clip = clipToHold (press.position); clip.isValid())
    {
        justPlaced.clear();
        selectClip (clip, false);
        return;
    }

    const int row = clipRowAt (press.position.y);

    if (row < 0 || row >= song.getNumGenerators())
        return;

    const auto start = snapToBar (xToBeat (press.position.x));
    heldBar = slotBounds (row, start, barLengthAt (start));
    repaint();
}

void PlaylistComponent::fingerHoldTakenBack()
{
    if (auto before = std::exchange (selectionBeforeHold, std::nullopt))
    {
        selectedClips = std::move (*before);
        pruneSelection();
        selectionChanged();
    }

    heldBar = {};
    repaint();
}

void PlaylistComponent::fingerMenu (const juce::MouseEvent& press)
{
    selectionBeforeHold.reset();
    heldBar = {};
    repaint();

    const auto area = juce::Rectangle<int> (1, 1).withPosition (press.getScreenPosition());

    if (clipToHold (press.position).isValid())
        showClipMenu (area);
    else
        showGridMenu (clipRowAt (press.position.y), snapToBar (xToBeat (press.position.x)), area);
}

void PlaylistComponent::showClipMenu (juce::Rectangle<int> screenArea)
{
    enum { openId = 1, choosePatternId, copyId, duplicateId, rangeId, deleteId };

    juce::PopupMenu menu;

    if (selectedClips.size() == 1)
    {
        const auto& clip = selectedClips.front();

        if (clip.hasType (model::ids::CLIP))
        {
            menu.addItem (openId, TRANS ("Open in Piano Roll"));
            menu.addItem (choosePatternId, TRANS ("Choose Pattern..."));
            menu.addSeparator();
        }
        else if (clip.hasType (model::ids::VISUALCLIP))
        {
            menu.addItem (openId, TRANS ("Open in editor"));
            menu.addSeparator();
        }
    }

    menu.addItem (copyId, TRANS ("Copy"));
    menu.addItem (duplicateId, TRANS ("Duplicate"));
    menu.addItem (rangeId, TRANS ("Select a Range from Here"));
    menu.addSeparator();
    menu.addItem (deleteId, TRANS ("Delete"));

    showFingerMenu (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                    [safe = juce::Component::SafePointer (this)] (int result)
    {
        // An undo may have taken the clips while the menu was up.
        if (safe == nullptr || safe->selectedClips.empty())
            return;

        switch (result)
        {
            case openId:       safe->openSelectedClip(); break;
            case copyId:       safe->copySelection(); break;
            case duplicateId:  safe->duplicateSelection(); break;
            case deleteId:     safe->deleteSelection(); break;

            case rangeId:
                safe->twoFingerScroll.pickRangeNext();
                safe->tellFinger (TRANS ("Drag across what to select"));
                break;

            case choosePatternId:
            {
                const auto clip = safe->selectedClips.front();

                for (int row = 0; row < safe->song.getNumGenerators(); ++row)
                    if (clip.hasType (model::ids::CLIP))
                        if (const auto bounds = safe->boundsForClip (row, clip))
                            safe->showPatternMenu (model::PlaylistClip (clip), *bounds);

                break;
            }

            default: break;
        }
    });
}

void PlaylistComponent::showGridMenu (int row, double beat, juce::Rectangle<int> screenArea)
{
    enum { pasteId = 1, selectAllId };

    // Paste is always offered: iOS asks the user before it lets an app look
    // at what is on the clipboard, which is no way to open a menu.
    juce::PopupMenu menu;
    menu.addItem (pasteId, TRANS ("Paste"));
    menu.addItem (selectAllId, TRANS ("Select All"), song.getLengthBeats() > 0.0);

    showFingerMenu (menu, juce::PopupMenu::Options().withTargetScreenArea (screenArea),
                    [safe = juce::Component::SafePointer (this), row, beat] (int result)
    {
        if (safe == nullptr)
            return;

        if (result == selectAllId)
            safe->selectAllClips();

        if (result == pasteId)
        {
            const juce::ScopedValueSetter<std::optional<std::pair<int, double>>> at (safe->pasteAt, std::pair { row, beat }, std::nullopt);
            safe->pasteClips();
        }
    });
}

void PlaylistComponent::mouseDown (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDown (e, getViewport(), [this, &e] { cancelGesture (e); }))
        return;

    // The volume's fader is up: a press on its knob goes on with it, and one
    // anywhere else puts it away.
    const bool goesOnWithVolume = volumePopup != nullptr && ! e.mods.isPopupMenu() && isVolumePopupFor (volumeKnobAt (e.position));

    if (! goesOnWithVolume)
        closeVolumePopup();

    // Its own transaction even where the press goes on to change nothing, so
    // that taking the gesture back can never reach the one before it.
    if ((isTouchUi || fingerDoes != Does::nothing) && ! goesOnWithVolume)
        undoManager.beginNewTransaction();

    selectionAtPress = selectionBeforeHold.value_or (selectedClips);

    mouseIsOver = true;
    lastMousePosition = e.position;
    grabKeyboardFocus();   // ⌘D and the tool keys are ours once the grid is clicked

    drag = {};

    if (fingerDoes == Does::nothing)
        getProperties().remove (noLongPressProperty);   // left by a knob drag that was cut off

    // Pressed here, and done on letting go over it, as a button is: a file
    // panel opened by the press would take the release with it.
    const int buttonRow = rowButtonAt (e.position);
    pressedButtonRow = e.mods.isPopupMenu() ? -1 : buttonRow;

    // Held or right-clicked, it is not the clip under it that was meant,
    // which that would delete.
    if (buttonRow >= 0 && pressedButtonRow < 0)
        return;

    if (pressedButtonRow >= 0)
    {
        if (onSelectGenerator)
            onSelectGenerator (song.getGenerator (pressedButtonRow).getId());

        repaint();
        return;
    }

    if (rackMode)
    {
        rackMouseDown (e);
        return;
    }

    if (markerLaneBounds().contains (e.position))
    {
        const auto marker = markerAt (e.position);

        if (e.mods.isPopupMenu())
        {
            if (marker)
                showMarkerMenu (*marker);
            else
                showLaneMenu (xToBeat (e.position.x), e.position);

            return;
        }

        // A press on empty lane does nothing: adding is a double click or the
        // menu, so a stray click here cannot litter the song with changes.
        if (marker)
        {
            drag = MarkerDrag { marker->state, xToBeat (e.position.x) - marker->beat, marker->beat };
            undoManager.beginNewTransaction();
            repaint();
        }

        return;
    }

    if (rulerBounds().contains (e.position))
    {
        // A right click clears the loop range; the plain click that used to is
        // the seek gesture now.
        if (e.mods.isRightButtonDown())
        {
            if (song.hasLoopRange())
            {
                undoManager.beginNewTransaction();
                song.clearLoopRange (&undoManager);
            }
            return;
        }

        // Drag the ruler to set the loop range. Grabbing within a few pixels of
        // an existing edge drags that edge (the other one becomes the anchor);
        // anywhere else starts a fresh range from that bar. A click that never
        // leaves its bar moves the transport there instead - see mouseUp.
        LoopDrag loop;
        loop.pressBeats = nearestBar (xToBeat (e.position.x));
        loop.anchorBeats = loop.pressBeats;

        if (song.hasLoopRange())
        {
            constexpr auto grabPixels = (float) forTouch (5, 14);
            if (std::abs (e.position.x - beatToX (song.getLoopStart())) <= grabPixels)
                loop.anchorBeats = song.getLoopEnd();
            else if (std::abs (e.position.x - beatToX (song.getLoopEnd())) <= grabPixels)
                loop.anchorBeats = song.getLoopStart();
        }

        drag = loop;
        undoManager.beginNewTransaction();
        return;
    }

    if (headerBounds().contains (e.position))
        return;   // header band; the tool buttons handle their own clicks

    // The disclosure and the automation lane both sit inside what used to be
    // plain row space, so they get first claim on the press.
    if (const int pressRow = rowAt (e.position.y);
        pressRow >= 0 && pressRow < song.getNumGenerators()
            && disclosureTarget (pressRow).contains (e.position))
    {
        toggleRowExpanded (pressRow);
        return;
    }

    if (const int laneRow = laneRowAt (e.position.y); laneRow >= 0)
    {
        auto generator = song.getGenerator (laneRow);

        if (laneSelectorBounds (laneRow).contains (e.position))
        {
            showLaneParamMenu (laneRow);
            return;
        }

        if (inLabelBand (e.position))
            return;   // the rest of the lane's label cell does nothing

        const auto info = displayedParamFor (generator.getId());
        const auto curveArea = automationCurveBounds (laneRow);
        auto point = autoPointAt (laneRow, e.position);

        // A right click deletes, the same gesture that erases clips. The
        // empty AUTOCURVE is left behind on the last point: undo of the delete
        // should put the point back, not have to resurrect the lane too.
        if (selection::isEraseGesture (e.mods))
        {
            if (point)
                if (auto lane = displayedLaneFor (generator))
                {
                    undoManager.beginNewTransaction();
                    lane->removePoint (*point, &undoManager);
                }

            return;
        }

        // On the line itself a single click deliberately does nothing -- a
        // double click inserts exactly on it (see mouseDoubleClick). Anywhere
        // else it adds a point where it was aimed and picks it straight up, so
        // add and place are one gesture and one undo.
        if (! point && isNearCurveSegment (laneRow, e.position))
            return;

        undoManager.beginNewTransaction();

        if (! point)
        {
            const auto beat = nearestFree (xToBeat (e.position.x), e.mods);
            const auto value = laneYToValue (e.position.y, info, curveArea);

            // The first point is what materialises the lane in the model.
            auto lane = displayedLaneFor (generator);
            if (! lane)
                lane = generator.addAutomationLane (info.target, info.param, &undoManager);

            point = lane->addPoint (beat, value, &undoManager);
        }

        drag = AutoPointDrag { point->state, info, laneRow, point->getBeat(), point->getValue() };
        repaint();
        return;
    }

    // What a finger has hold of may reach past its own row.
    const auto fingerClip = fingerDoes == Does::tap ? clipUnderFinger (e.position)
                                : fingerDoes == Does::move || fingerDoes == Does::stretch ? placeUnderFinger (e.position).item
                                                                                         : juce::ValueTree();
    const int row = fingerClip.isValid() ? rowOf (fingerClip) : clipRowAt (e.position.y);

    if (fingerDoes == Does::band)
    {
        beginRubberBand (e);
        return;
    }

    if (row < 0 || row >= song.getNumGenerators())
    {
        if (fingerDoes == Does::tap)
            clearSelection();

        return;
    }

    auto generator = song.getGenerator (row);

    if (inLabelBand (e.position))
    {
        if (! e.mods.isPopupMenu())
            if (const auto kind = rowSwitchAt (row, e.position); kind != RowSwitch::none)
            {
                toggleRowSwitch (row, kind);
                return;
            }

        if (! e.mods.isPopupMenu() && beginVolumeDrag (e))
            return;

        // The track is what is chosen now, and what the panel beside the
        // playlist shows: a clip left selected unseen would be what Backspace
        // deletes.
        clearSelection();

        if (onSelectGenerator)
            onSelectGenerator (generator.getId());

        if (e.mods.isPopupMenu() && onGeneratorMenu)
        {
            const juce::Rectangle<int> label ((int) labelBandLeft(), (int) rowY (row),
                                              labelColumnWidth(), rowHeight());
            onGeneratorMenu (generator.getId(), localAreaToGlobal (label));
        }
        else
        {
            beginRowDrag (generator, e.position);
        }

        return;
    }

    const auto clickBeat = xToBeat (e.position.x);
    const auto placement = fingerDoes != Does::nothing ? placementFor (fingerClip) : placementAt (generator, clickBeat);

    if (placement)
        justPlaced.clear();

    // One transaction per gesture, so a whole paint or erase drag is one undo.
    undoManager.beginNewTransaction();

    // A right click on a clip that is part of the selection takes the whole
    // selection away. Sweeping clips out one by one is what the erase gesture
    // below is for; once a set has been picked out deliberately, "delete this"
    // is the only thing a right click on it can mean.
    if (selection::isEraseGesture (e.mods) && selectedClips.size() > 1
            && placement && isSelected (placement->state))
    {
        deleteSelection();
        updateHover (e.position);
        return;
    }

    if (selection::isEraseGesture (e.mods))
    {
        drag = EraseDrag {};
        eraseClip (row, clickBeat);
        return;
    }

    if (placement)
    {
        const auto bounds = slotBounds (row, placement->start, placement->length);
        const auto extend = selection::isExtendModifier (e.mods);

        // The grip on the right edge resizes: an audio clip's placement by
        // the beat, a pattern clip's pattern (or with ⌘ its placement) by the
        // bar. Select it too, so the resize
        // reads as happening to the clip it highlights -- but never take it
        // out of the selection: the edge of a selected clip resizes every
        // selected clip of the same kind (see trimSelectionTo), so the clip
        // has to stay in it. Checked before the chevron, which it overlaps
        // by a few pixels at the corner.
        //
        // Both only where they are drawn (clipControlsRespond): on a touch
        // screen a tap on an unselected clip's corner is a tap on the clip.
        // What a finger took hold of is settled already (fingerIsOn): the grip
        // to stretch, and to move the clip itself wherever it is held.
        const bool live = clipControlsRespond (placement->state);
        const bool byFinger = fingerDoes != Does::nothing;
        const bool onGrip = byFinger ? fingerDoes == Does::stretch : live && trimHandleBounds (bounds).contains (e.position);

        if (onGrip)
        {
            // A pattern clip's grip resizes the pattern itself, not the clip:
            // repeating a pattern is just painting it again, which a paint
            // drag already does. ⌘ is left to resize the placement on its own
            // (cutting the pattern short or repeating it) -- ⌘ on a clip is a
            // duplicate drag, but nothing duplicates from a grip, so the key
            // is free here. The settings can have it the other way round.
            if (placement->isPattern() && shortcuts::edgeDragResizesPattern (e.mods))
            {
                const model::PlaylistClip clip (placement->state);

                if (auto pattern = generator.findPattern (clip.getPatternId()))
                {
                    if (! isSelected (placement->state))
                        selectClip (placement->state, false);

                    toldBlocked = false;
                    drag = PatternLengthDrag { placement->state, patternLengthFollowers (generator, *pattern), placement->getEnd(),
                                               byFinger ? std::optional (pattern->getLengthBeats()) : std::nullopt,
                                               byFinger ? clickBeat - placement->getEnd() : 0.0 };
                }

                return;
            }

            if (! isSelected (placement->state))
                selectClip (placement->state, extend);

            TrimDrag trim { placement->state, {}, placement->getEnd(), byFinger ? clickBeat - placement->getEnd() : 0.0 };

            for (const auto& state : selectedClips)
                if (state.getType() == placement->state.getType())
                    trim.targets.push_back (state);

            drag = std::move (trim);
            return;
        }

        // The chevron swaps which pattern the clip plays: it must not also
        // select the clip or start a move.
        if (live && (! byFinger || fingerDoes == Does::tap) && placement->isPattern()
            && patternMenuBounds (bounds).contains (e.position))
        {
            showPatternMenu (model::PlaylistClip (placement->state), patternMenuBounds (bounds));
            return;
        }

        // ⇧ on a clip with the paint tool up is the rubber band, not a grab
        // (see bandStartsOnClips): the band has to be able to start on a clip
        // or a painted section could never be banded at all. A click that
        // never moves is still the ⇧-click toggle, so the toggle is armed
        // the way ⌘'s is below and mouseDrag / mouseUp decide. Nothing is
        // selected or cleared yet: the click keeps the selection and toggles
        // one clip, the band replaces it, and neither is known until then.
        if (bandStartsOnClips (e.mods))
        {
            drag = RubberBandDrag { {}, e.position, {}, placement->state };
            updateHover (e.position);
            return;
        }

        MoveDrag move;

        // ⌘ on a clip is two gestures at once, and which one it is only
        // becomes clear when the mouse either moves or does not: a drag from
        // here duplicates the selection, a click alone is the selection
        // toggle it has always been. So arm both and let mouseDrag/mouseUp
        // decide. Whichever tool is up: painting a section is exactly when
        // copying the bars just painted is worth having.
        if (selection::isDuplicateModifier (e.mods))
        {
            // Only a clip that was already selected has a toggle to hold
            // back; adding an unselected one to the selection is what a
            // duplicate drag needs anyway, so that half happens now.
            if (isSelected (placement->state))
                move.pendingToggle = placement->state;
            else
                selectClip (placement->state, true);
        }
        else
        {
            selectClip (placement->state, extend);

            // ⇧-clicking a clip that was selected takes it back out again,
            // and then there is nothing under the pointer left to drag.
            if (! isSelected (placement->state))
            {
                updateHover (e.position);
                return;
            }
        }

        // Drag from here moves the selection. Snapshot the starts now so the
        // move is always relative to where the gesture began.
        move.grabOffsetBeats = clickBeat - placement->start;
        move.anchorOriginStart = placement->start;
        move.lastStart = placement->start;

        for (const auto& state : selectedClips)
            if (auto selected = placementFor (state))
                move.originStarts.push_back (selected->start);

        move.fine = std::none_of (selectedClips.begin(), selectedClips.end(), snapsToBars);
        drag = std::move (move);
        return;
    }

    if (getEffectiveTool (e.mods) == Tool::paint)
    {
        // With anything but what was just put down selected, a tap beside it
        // is a finger letting go.
        if (fingerDoes == Does::tap && ! selectedClips.empty() && selectedClips != justPlaced)
        {
            clearSelection();
            return;
        }

        // The clips this gesture paints become the selection, the way a note
        // just drawn does in the piano roll: Backspace takes them away again
        // and ⌘D chains them, without having to find them first.
        clearSelection();

        if (song.getGenerator (row).isVisual())
        {
            // Only where there is room: a click inside a clip is handled above.
            if (! isRangeFree (song.getGenerator (row), snapFine (clickBeat), fineStep()))
                return;

            drag = FlipbookDrag { row, clickBeat, false };
            repaint();
            return;
        }

        drag = PaintDrag {};

        if (auto painted = paintClip (row, clickBeat); painted.isValid())
        {
            addToSelection (painted);
            justPlaced = selectedClips;
        }
        else if (fingerDoes == Does::tap && patternForRow (generator))
        {
            tellFinger (TRANS ("No room for the Pattern here: the next clip is too close"));
        }

        updateHover (e.position);
        return;
    }

    beginRubberBand (e);
}

void PlaylistComponent::beginRubberBand (const juce::MouseEvent& e)
{
    // Select tool on empty space: rubber band. ⌘ adds to what is already
    // selected, so the band starts from the current selection rather than
    // replacing it. ⇧ does not: holding it is what asked for the select tool
    // in the first place, so it cannot also mean "add", and a ⇧-band from the
    // paint tool has to be able to start a fresh selection.
    if (! selection::isRubberBandExtendModifier (e.mods))
        clearSelection();

    drag = RubberBandDrag { {}, e.position, selectedClips, {} };
    updateHover (e.position);
}

void PlaylistComponent::mouseDrag (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    if (twoFingerScroll.mouseDrag (e, getViewport()))
        return;

    lastMousePosition = e.position;

    if (pressedButtonRow >= 0)
        return;

    // Before the rack's early return: its rows are dragged the same way.
    if (auto* row = dragAs<RowDrag>())
    {
        dragRowTo (*row, e);
        return;
    }

    if (auto* volume = dragAs<VolumeDrag>())
    {
        dragVolumeTo (*volume, e);
        return;
    }

    if (rackMode)
        return;

    std::visit ([this, &e] (auto& state) { continueDrag (state, e); }, drag);
}

int PlaylistComponent::gridRowUnder (juce::Point<float> position) const
{
    const int row = clipRowAt (position.y);
    const bool insideGrid = ! inLabelBand (position)
                                && ! headerBounds().contains (position)
                                && row >= 0 && row < song.getNumGenerators();
    return insideGrid ? row : -1;
}

void PlaylistComponent::continueDrag (PaintDrag&, const juce::MouseEvent& e)
{
    // paintClip is a no-op unless the pointer has entered an empty
    // slot, which is what keeps the model (and the sync) quiet.
    const int row = gridRowUnder (e.position);

    if (row < 0)
        return;

    if (auto painted = paintClip (row, xToBeat (e.position.x)); painted.isValid())
    {
        addToSelection (painted);
        justPlaced = selectedClips;
        updateHover (e.position);
    }
}

void PlaylistComponent::continueDrag (EraseDrag&, const juce::MouseEvent& e)
{
    if (const int row = gridRowUnder (e.position); row >= 0)
        eraseClip (row, xToBeat (e.position.x));
}

void PlaylistComponent::continueDrag (FlipbookDrag& flipbook, const juce::MouseEvent& e)
{
    if (e.getDistanceFromDragStart() > 3)
        flipbook.dragged = true;
    repaint();
}

void PlaylistComponent::continueDrag (MoveDrag& move, const juce::MouseEvent& e)
{
    // The press armed a toggle in case this was a click; the mouse has
    // now moved, so it is a drag and the toggle is off.
    move.pendingToggle = {};

    // Nearest bar line, not the one below: a clip sitting on a bar line
    // -- which is where every clip is -- would otherwise slide a whole
    // bar back the instant the pointer moved a pixel left, while
    // needing a full bar of travel to move forward. Nearest makes the
    // two directions alike, with half a bar of slack around standing
    // still. The grab offset is already taken off, so this measures
    // from where the clip is rather than from the pointer.
    //
    // Audio and picture clips follow the fine grid instead, and while
    // Alt is held, the pointer itself: a sample is placed against what
    // it sounds with, which is rarely a bar line.
    const auto beat = xToBeat (e.position.x);

    // The move may just have cleared the origin the copies are waiting for.
    if (dragSelectionTo (move, move.fine ? nearestFree (beat - move.grabOffsetBeats, e.mods)
                                         : nearestBar (beat - move.grabOffsetBeats), e.mods))
        syncDragDuplicate (move, e.mods);
}

void PlaylistComponent::continueDrag (TrimDrag& trim, const juce::MouseEvent& e)
{
    const auto beat = xToBeat (e.position.x) - trim.grabOffsetBeats;
    const auto start = (double) trim.clip[model::ids::start];

    if (! snapsToBars (trim.clip))
    {
        // The fine grid, not bars: a dropped file is almost never a
        // whole number of bars long, and a picture is cut to the music,
        // so bar-snapping a trim would only ever be in the way.
        const auto shortest = selection::isSnapOverrideModifier (e.mods) ? 1.0 / 16.0 : fineStep();
        trimSelectionTo (trim, std::max (nearestFree (beat, e.mods), start + shortest));
    }
    else
    {
        // A pattern clip is laid down in bars, so it is resized in bars:
        // the nearest bar line, the same slack a move has, and never
        // shorter than the bar the clip starts in.
        trimSelectionTo (trim, std::max (nearestBar (beat), start + barLengthAt (start)));
    }
}

void PlaylistComponent::continueDrag (PatternLengthDrag& edge, const juce::MouseEvent& e)
{
    const auto start = (double) edge.clip[model::ids::start];
    dragPatternLengthTo (edge, std::max (nearestBar (xToBeat (e.position.x) - edge.grabOffsetBeats), start + barLengthAt (start)));
}

void PlaylistComponent::continueDrag (LoopDrag& loop, const juce::MouseEvent& e)
{
    dragLoopTo (loop, xToBeat (e.position.x));
}

void PlaylistComponent::continueDrag (MarkerDrag& marker, const juce::MouseEvent& e)
{
    dragMarkerTo (marker, xToBeat (e.position.x) - marker.grabOffsetBeats);
}

void PlaylistComponent::continueDrag (AutoPointDrag& point, const juce::MouseEvent& e)
{
    dragAutoPointTo (point, e.position, e.mods);
}

void PlaylistComponent::continueDrag (RubberBandDrag& band, const juce::MouseEvent& e)
{
    // A band armed on a clip (⇧ with the paint tool) held its toggle
    // back in case this was a click. The mouse has moved, so it is a
    // band, and a ⇧-band starts a fresh selection just as one from
    // empty space does.
    if (band.pendingToggle.isValid())
    {
        band.pendingToggle = {};
        clearSelection();
    }

    updateRubberBand (band, e.position);
}

void PlaylistComponent::cancelGesture (const juce::MouseEvent& e)
{
    // Whatever the first finger painted, moved or erased goes back, and the
    // drag is wound up as if the finger had lifted without meaning anything.
    const bool wasVolume = dragAs<VolumeDrag>() != nullptr;

    if (wasVolume)
        takeBackVolumeDrag();
    else
        undoManager.undoCurrentTransactionOnly();

    drag = {};
    pressedButtonRow = -1;

    if (wasVolume)
    {
        getProperties().remove (noLongPressProperty);
        closeVolumePopup();
    }

    selectedClips = std::exchange (selectionAtPress, {});
    pruneSelection();
    selectionChanged();
    mouseUp (e);
}

void PlaylistComponent::mouseUp (const juce::MouseEvent& event)
{
    const auto e = withModifiers (event, touchModifiers);
    const int releasedRow = std::exchange (pressedButtonRow, -1);

    if (twoFingerScroll.mouseUp (e, getViewport()))
        return;

    if (releasedRow >= 0)
    {
        repaint();

        if (rowButtonAt (e.position) == releasedRow)
        {
            const auto generator = song.getGenerator (releasedRow);
            (rowNeed (generator) == RowNeed::voice ? onGetVoice : onLoadBacking) (generator.getId());
        }

        return;
    }

    if (dragAs<RowDrag>() != nullptr)
        dropRow();

    if (dragAs<VolumeDrag>() != nullptr)
    {
        endVolumeDrag (e);
        return;
    }

    if (rackMode)
        return;

    // A ruler click that never grew into a drag moves the transport to the bar
    // it landed on. Clearing the loop moved to the ruler's right click.
    if (const auto* loop = dragAs<LoopDrag>(); loop != nullptr && ! loop->moved && onSeek)
        onSeek (loop->pressBeats);

    // An armed toggle that never became a drag was a plain ⌘ or ⇧ click, and
    // those add the clip to the selection or take it out again. A move's
    // copies stay in the song; only the handle on them goes with the drag.
    juce::ValueTree pendingToggle;

    if (const auto* move = dragAs<MoveDrag>())
        pendingToggle = move->pendingToggle;
    else if (const auto* band = dragAs<RubberBandDrag>())
        pendingToggle = band->pendingToggle;

    if (pendingToggle.isValid())
        selectClip (pendingToggle, true);

    if (const auto* flipbook = dragAs<FlipbookDrag>();
        flipbook != nullptr && flipbook->row >= 0 && flipbook->row < song.getNumGenerators())
    {
        const auto generator = song.getGenerator (flipbook->row);
        askForFlipbook (generator, flipbookRange (generator, flipbook->anchor, xToBeat (e.position.x), flipbook->dragged));
    }

    // The hover ghost is a click's bar again.
    drag = {};
    updateHover (e.position);
    repaint();
}

void PlaylistComponent::askForFlipbook (const model::Generator& generator, std::pair<double, double> range)
{
    const auto [lo, hi] = range;

    if (hi - lo <= beatTolerance || ! onNewFlipbook)
        return;

    // Async: the host opens a window, which must not happen under this
    // component's own mouse handling.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer (this),
                                      id = generator.getId(), start = lo, length = hi - lo]
    {
        if (safe != nullptr && safe->onNewFlipbook)
            safe->onNewFlipbook (id, start, length);
    });
}

bool PlaylistComponent::cancelDrag()
{
    if (! isDragging())
        return false;

    twoFingerScroll.editCalledOff();

    if (const auto* band = dragAs<RubberBandDrag>())
    {
        // These only ever changed the selection or what is drawn, so there
        // is nothing in the song to take back -- and no transaction of their
        // own was opened to take it back from.
        selectedClips = band->baseSelection;
        selectionChanged();
    }
    else if (dragAs<VolumeDrag>() != nullptr)
    {
        takeBackVolumeDrag();
        getProperties().remove (noLongPressProperty);
    }
    else if (dragAs<RowDrag>() == nullptr)
    {
        // Everything else opened a transaction at the press and wrote into
        // it; taking that back puts the song as it was before the press.
        undoManager.undoCurrentTransactionOnly();
    }

    // As mouseUp winds a drag up, but without what a release means: no
    // toggle for an armed click, no flipbook made, no seek.
    drag = {};
    pruneSelection();
    selectionChanged();
    updateHover (lastMousePosition);
    repaint();
    return true;
}

} // namespace carve::app
