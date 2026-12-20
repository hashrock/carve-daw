// Patterns: automatic pattern names, a pattern's notes, and its controller
// curves.

#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// Automatic pattern names

juce::String patternStemForGenerator (const juce::String& generatorName)
{
    const auto trimmed = generatorName.trim();

    // Two characters, or all of them if there are fewer. A generator with no
    // name at all still has to number its patterns from something.
    return trimmed.isEmpty() ? juce::String ("Pt") : trimmed.substring (0, 2);
}

juce::String patternStemForCopy (const juce::String& patternName)
{
    const auto trimmed = patternName.trim();

    if (trimmed.isEmpty())
        return "Pt";

    int end = trimmed.length();
    while (end > 0 && juce::CharacterFunctions::isDigit (trimmed[end - 1]))
        --end;

    // All digits ("12"): there is no stem to keep, so it numbers like a
    // nameless pattern rather than coming back as an empty name.
    if (end == 0)
        return "Pt";

    // A name that ended in a number keeps whatever separator it already had,
    // so "Ba1" clones to "Ba2" and "Bass 1" to "Bass 2". One that ended in
    // anything else gains a space, so "Melody" clones to "Melody 2" and not
    // to "Melody2".
    return end < trimmed.length() ? trimmed.substring (0, end)
                                  : trimmed + " ";
}

//==============================================================================
// Pattern

int Pattern::getNumNotes() const
{
    return countChildren (state, ids::NOTE);
}

Note Pattern::getNote (int index) const
{
    return Note (getChildOfType (state, ids::NOTE, index));
}

std::vector<Note> Pattern::getNotes() const
{
    return collectChildren<Note> (state, ids::NOTE);
}

Note Pattern::addNote (double startBeats, double lengthBeats, int pitch, int velocity, juce::UndoManager* um)
{
    // Through the same clamps the setters use: a note that arrives wrong from
    // a MIDI file or a clipboard should be as impossible as one edited wrong.
    juce::ValueTree note (ids::NOTE);
    note.setProperty (ids::start, Note::clampStart (startBeats), nullptr);
    note.setProperty (ids::length, Note::clampLength (lengthBeats), nullptr);
    note.setProperty (ids::pitch, Note::clampPitch (pitch), nullptr);
    note.setProperty (ids::velocity, Note::clampVelocity (velocity), nullptr);
    state.appendChild (note, um);
    return Note (note);
}

void Pattern::removeNote (const Note& note, juce::UndoManager* um)
{
    state.removeChild (note.state, um);
}

void Pattern::clearNotes (juce::UndoManager* um)
{
    // Backwards, because removing a child shuffles everything after it down.
    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType (ids::NOTE))
            state.removeChild (i, um);
}

void Pattern::copyNotesFrom (const Pattern& source, juce::UndoManager* um)
{
    if (source.state == state)
        return;

    clearNotes (um);

    // createCopy rather than the note's four properties: a NOTE that grows a
    // fifth one later should copy without anyone having to remember this.
    for (const auto& note : source.getNotes())
        state.appendChild (note.state.createCopy(), um);
}


//==============================================================================
// Controller curves

namespace
{
    const char* controllerKey (Pattern::Controller controller)
    {
        switch (controller)
        {
            case Pattern::Controller::pitchBend:  return "bend";
            case Pattern::Controller::modWheel:   return "mod";
            case Pattern::Controller::singPitch:  return "pitch";
            case Pattern::Controller::singDynamics:  return "dyn";
        }

        return "mod";
    }

    bool isPointOf (const juce::ValueTree& child, Pattern::Controller controller)
    {
        return child.hasType (ids::CTRL) && child[ids::kind].toString() == controllerKey (controller);
    }
}

std::vector<Pattern::ControllerPoint> Pattern::getControllerPoints (Controller controller) const
{
    std::vector<ControllerPoint> points;

    for (const auto& child : state)
        if (isPointOf (child, controller))
            points.push_back ({ (double) child[ids::beat], clampValue (controller, (float) child[ids::value]) });

    // Kept in order on every write, and sorted here anyway: a hand-edited
    // file is not bound by that.
    std::stable_sort (points.begin(), points.end(),
                      [] (const ControllerPoint& a, const ControllerPoint& b) { return a.beat < b.beat; });
    return points;
}

bool Pattern::hasControllerPoints (Controller controller) const
{
    for (const auto& child : state)
        if (isPointOf (child, controller))
            return true;

    return false;
}

float Pattern::getControllerValue (Controller controller, double beat) const
{
    return valueOn (getControllerPoints (controller), beat);
}

float Pattern::valueOn (const std::vector<ControllerPoint>& points, double beat)
{
    // Every kind rests at 0 before its first point.
    if (points.empty() || beat < points.front().beat)
        return 0.0f;

    // The first point after the beat; the line from the one before it.
    const auto after = std::upper_bound (points.begin(), points.end(), beat,
                                         [] (double b, const ControllerPoint& p) { return b < p.beat; });

    if (after == points.end())
        return points.back().value;

    const auto& a = *(after - 1);
    const auto& b = *after;
    const auto span = b.beat - a.beat;
    const auto t = span > 0.0 ? (float) ((beat - a.beat) / span) : 1.0f;
    return a.value + (b.value - a.value) * t;
}

void Pattern::removeControllerPoints (Controller controller, double from, double to, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    for (int i = state.getNumChildren(); --i >= 0;)
    {
        const auto child = state.getChild (i);

        if (isPointOf (child, controller))
            if (const double beat = child[ids::beat]; beat >= from && beat <= to)
                state.removeChild (i, um);
    }
}

void Pattern::replaceControllerPoints (Controller controller, double from, double to,
                                       const std::vector<ControllerPoint>& points, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    const auto length = getLengthBeats();
    from = juce::jlimit (0.0, length, from);
    to = juce::jlimit (0.0, length, to);

    removeControllerPoints (controller, from, to, um);

    // Where the search for the next point's place starts. The points almost
    // always arrive in beat order, and then the next one's place is after
    // this one's: searching from there rather than from the top keeps a
    // long curve (a UST import draws thousands of points) from costing the
    // square of its length.
    int searchFrom = 0;
    double previousBeat = -std::numeric_limits<double>::infinity();

    for (const auto& point : points)
    {
        if (point.beat < from || point.beat > to)
            continue;

        juce::ValueTree node (ids::CTRL);
        node.setProperty (ids::kind, controllerKey (controller), nullptr);
        node.setProperty (ids::beat, point.beat, nullptr);
        node.setProperty (ids::value, clampValue (controller, point.value), nullptr);

        if (point.beat < previousBeat)
            searchFrom = 0;

        // In beat order among the curve's points, after the notes' position
        // in the list does not matter: readers pick CTRL children by type.
        int index = state.getNumChildren();

        for (int i = searchFrom; i < state.getNumChildren(); ++i)
        {
            const auto child = state.getChild (i);

            if (isPointOf (child, controller) && (double) child[ids::beat] > point.beat)
            {
                index = i;
                break;
            }
        }

        state.addChild (node, index, um);
        searchFrom = index + 1;
        previousBeat = point.beat;
    }
}

void Pattern::replaceControllerSpan (Controller controller, double from, double to,
                                     const std::vector<ControllerPoint>& points, juce::UndoManager* um)
{
    if (from > to)
        std::swap (from, to);

    constexpr double pin = spanPinBeats;
    const auto existing = getControllerPoints (controller);
    const auto length = getLengthBeats();
    const auto before = from - pin, after = to + pin;

    std::vector<ControllerPoint> withPins;

    if (before >= 0.0)
        withPins.push_back ({ before, valueOn (existing, before) });

    withPins.insert (withPins.end(), points.begin(), points.end());

    if (after <= length)
        withPins.push_back ({ after, valueOn (existing, after) });

    replaceControllerPoints (controller, juce::jmax (0.0, before), juce::jmin (length, after), withPins, um);
}

void Pattern::removeControllerIfResting (Controller controller, juce::UndoManager* um)
{
    const auto points = getControllerPoints (controller);

    if (! points.empty()
         && std::all_of (points.begin(), points.end(), [] (const ControllerPoint& p) { return std::abs (p.value) < 1.0e-4f; }))
        removeControllerPoints (controller, points.front().beat, points.back().beat, um);
}

void Pattern::copyControllersFrom (const Pattern& source, juce::UndoManager* um)
{
    if (source.state == state)
        return;

    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType (ids::CTRL))
            state.removeChild (i, um);

    for (const auto& child : source.state)
        if (child.hasType (ids::CTRL))
            state.appendChild (child.createCopy(), um);
}

} // namespace carve::model
