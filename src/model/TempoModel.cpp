// Tempo and time signature changes, and turning beats into seconds and
// bars and back.

#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// Tempo and time signature

namespace
{
    template <typename Change>
    std::vector<Change> collectSorted (const juce::ValueTree& parent, const juce::Identifier& type)
    {
        auto result = collectChildren<Change> (parent, type);

        // Beat order is what every walk below assumes; the tree keeps whatever
        // order things were added in.
        //
        // Stable, so that if two changes ever do share a beat -- which nothing
        // this code writes can produce, but a tree assembled in memory could,
        // before dropDuplicateChanges gets to it -- document order decides
        // which is in force, rather than whichever the sort happened to leave
        // last. That is what makes "the load keeps the one that was in force"
        // mean anything. It costs a temporary buffer per call, which these
        // lists are far too short for anyone to notice.
        std::stable_sort (result.begin(), result.end(),
                          [] (const Change& a, const Change& b)
                          { return a.getStartBeat() < b.getStartBeat(); });

        return result;
    }

    // Whether a sibling of `change` already sits on `beat`. What stops a drag
    // from stacking one change on another; the two setStartBeat methods share
    // it because a tempo change and a signature change live in their own
    // lists, so a beat is only occupied by a change of the same kind.
    bool beatTakenBySibling (const juce::ValueTree& change, double beat)
    {
        const auto parent = change.getParent();

        if (! parent.isValid())
            return false;

        for (const auto& sibling : parent)
            if (sibling != change && sibling.hasType (change.getType())
                 && isSameBeat ((double) sibling.getProperty (ids::start), beat))
                return true;

        return false;
    }

    // The shared body of TempoChange::setStartBeat and TimeSigChange's.
    void moveChangeTo (juce::ValueTree change, double beat, juce::UndoManager* um)
    {
        const auto target = juce::jmax (0.0, beat);

        if (! beatTakenBySibling (change, target))
            change.setProperty (ids::start, target, um);
    }

    // The change of this kind sitting on this beat. Walks the children rather
    // than collectSorted's vector: this is a point query, order means nothing
    // to it, and it runs on the marker drag path once per mouse move.
    template <typename Change>
    std::optional<Change> findChangeAt (const juce::ValueTree& parent,
                                        const juce::Identifier& type, double beat)
    {
        for (const auto& child : parent)
            if (child.hasType (type) && isSameBeat ((double) child.getProperty (ids::start), beat))
                return Change (child);

        return std::nullopt;
    }

    // A change node, built before it is appended -- the way every other add in
    // this file works: one undoable action instead of three, and the node is
    // never briefly in the list without the beat it belongs on. The payload is
    // whatever the kind of change carries.
    template <typename Change, typename WritePayload>
    Change appendChange (juce::ValueTree parent, const juce::Identifier& type,
                         double beat, WritePayload&& writePayload, juce::UndoManager* um)
    {
        juce::ValueTree change (type);
        change.setProperty (ids::start, beat, nullptr);
        writePayload (change);
        parent.appendChild (change, um);
        return Change (change);
    }
} // namespace

void TempoChange::setStartBeat (double beat, juce::UndoManager* um)
{
    moveChangeTo (state, beat, um);
}

void TimeSigChange::setStartBeat (double beat, juce::UndoManager* um)
{
    moveChangeTo (state, beat, um);
}

std::vector<TempoChange> Song::getTempoChanges() const
{
    return collectSorted<TempoChange> (state.getChildWithName (ids::TEMPOS), ids::TEMPO);
}

std::optional<TempoChange> Song::findTempoChangeAt (double beat) const
{
    return findChangeAt<TempoChange> (state.getChildWithName (ids::TEMPOS), ids::TEMPO, beat);
}

TempoChange Song::addTempoChange (double startBeat, double bpm, juce::UndoManager* um)
{
    // Clamped before the lookup, not after: setStartBeat clamps too, so a beat
    // before the song would otherwise be looked up where it was asked for and
    // written where it lands.
    const auto beat = juce::jmax (0.0, startBeat);

    if (auto existing = findTempoChangeAt (beat))
        return *existing;

    return appendChange<TempoChange> (getOrCreateChild (state, ids::TEMPOS), ids::TEMPO, beat,
                                      [bpm] (juce::ValueTree& change)
                                      {
                                          change.setProperty (ids::bpm, TempoChange::clampBpm (bpm),
                                                              nullptr);
                                      },
                                      um);
}

void Song::removeTempoChange (const TempoChange& change, juce::UndoManager* um)
{
    state.getChildWithName (ids::TEMPOS).removeChild (change.state, um);
}

double Song::getTempoAt (double beat) const
{
    double bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        if (change.getStartBeat() > beat)
            break;

        bpm = change.getBpm();
    }

    return bpm;
}

std::vector<TimeSigChange> Song::getTimeSigChanges() const
{
    return collectSorted<TimeSigChange> (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG);
}

std::optional<TimeSigChange> Song::findTimeSigChangeAt (double beat) const
{
    return findChangeAt<TimeSigChange> (state.getChildWithName (ids::TIMESIGS), ids::TIMESIG, beat);
}

TimeSigChange Song::addTimeSigChange (double startBeat, TimeSignature sig, juce::UndoManager* um)
{
    const auto beat = juce::jmax (0.0, startBeat);

    if (auto existing = findTimeSigChangeAt (beat))
        return *existing;

    return appendChange<TimeSigChange> (getOrCreateChild (state, ids::TIMESIGS), ids::TIMESIG, beat,
                                        [sig] (juce::ValueTree& change)
                                        {
                                            change.setProperty (ids::numerator, juce::jmax (1, sig.numerator), nullptr);
                                            change.setProperty (ids::denominator, juce::jmax (1, sig.denominator), nullptr);
                                        },
                                        um);
}

void Song::removeTimeSigChange (const TimeSigChange& change, juce::UndoManager* um)
{
    state.getChildWithName (ids::TIMESIGS).removeChild (change.state, um);
}

TimeSignature Song::getTimeSigAt (double beat) const
{
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        if (change.getStartBeat() > beat)
            break;

        sig = change.getSignature();
    }

    return sig;
}

double Song::secondsFromBeats (double beats) const
{
    if (beats <= 0.0)
        return 0.0;

    // getTempo and getBpm both floor what they return, so nothing below has to
    // guard against dividing by zero.
    double seconds = 0.0, cursor = 0.0, bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        const auto at = change.getStartBeat();

        if (at >= beats)
            break;

        if (at > cursor)
        {
            seconds += (at - cursor) * 60.0 / bpm;
            cursor = at;
        }

        bpm = change.getBpm();
    }

    return seconds + (beats - cursor) * 60.0 / bpm;
}

double Song::beatsFromSeconds (double seconds) const
{
    if (seconds <= 0.0)
        return 0.0;

    double elapsed = 0.0, cursor = 0.0, bpm = getTempo();

    for (const auto& change : getTempoChanges())
    {
        const auto at = change.getStartBeat();

        if (at > cursor)
        {
            const auto span = (at - cursor) * 60.0 / bpm;

            // The answer falls inside this stretch of constant tempo.
            if (elapsed + span >= seconds)
                return cursor + (seconds - elapsed) * bpm / 60.0;

            elapsed += span;
            cursor = at;
        }

        bpm = change.getBpm();
    }

    return cursor + (seconds - elapsed) * bpm / 60.0;
}

namespace
{
    // A count of bars, as the int the rulers and the bar numbers take. A song
    // can arrive with a beat no ruler reaches (a loop start of 2e11 beats in
    // a hand-written .carve), and casting that many bars to an int was
    // undefined behaviour; held to a billion bars, far past any song, it is
    // just a very large bar number.
    int toBarCount (double bars)
    {
        constexpr double most = 1.0e9;
        return (int) juce::jlimit (-most, most, std::isnan (bars) ? 0.0 : bars);
    }
}

Song::BarsAndBeats Song::toBarsAndBeats (double beat) const
{
    // A tolerance, because a bar line computed by division lands a hair either
    // side of the beat a clip was snapped to.
    constexpr double tolerance = 1.0e-9;

    int bar = 0;
    double cursor = 0.0;
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        const auto at = change.getStartBeat();

        if (at > beat)
            break;

        if (at > cursor)
        {
            // ceil, not floor: a change that lands mid-bar cuts that bar short
            // rather than being swallowed by it, which is what every DAW does
            // and what keeps this agreeing with beatOfBar.
            bar = toBarCount ((double) bar + std::ceil ((at - cursor) / sig.getBeatsPerBar() - tolerance));
            cursor = at;
        }

        sig = change.getSignature();
    }

    const auto into = beat - cursor;
    const auto barsIn = std::floor (into / sig.getBeatsPerBar() + tolerance);

    return { toBarCount ((double) bar + barsIn), into - barsIn * sig.getBeatsPerBar() };
}

double Song::beatOfBar (int bar) const
{
    constexpr double tolerance = 1.0e-9;

    int barCursor = 0;
    double cursor = 0.0;
    TimeSignature sig;

    for (const auto& change : getTimeSigChanges())
    {
        const auto at = change.getStartBeat();

        // Matches toBarsAndBeats: a short bar before the change still counts.
        const auto barsUntil = toBarCount (std::ceil ((at - cursor) / sig.getBeatsPerBar() - tolerance));

        if ((double) barCursor + barsUntil > bar)
            break;

        barCursor += barsUntil;
        cursor = at;
        sig = change.getSignature();
    }

    return cursor + (bar - barCursor) * sig.getBeatsPerBar();
}

} // namespace carve::model
