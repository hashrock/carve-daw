// A UTAU singer's part with chords in it: where several notes sound at once
// (model::singing::polyphonicSpans), the sung line is not drawn and the pitch
// tool leaves the drawn pitch there alone (model::singing::drawPitchStroke).
//
// "At once" is as the singer sings it, not as the notes overlap: a note the
// next one follows on from is cut where that one starts (the sync gives it
// hasNext, and voice::utau::layoutNote ends its sound under the next one's
// head), so only notes whose chain is broken -- starting together -- sound
// under a later one. The oracle below restates that rule from the note list
// itself, independent of the sweep under test.

#include <algorithm>
#include <cmath>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <rapidcheck.h>

#include "PropertyGenerators.h"
#include "model/Singing.h"

using namespace carve::model;
using Catch::Matchers::WithinAbs;
using singing::BeatSpan;

namespace
{
using Controller = Pattern::Controller;

struct Fixture
{
    Song song = Song::create ("Chords");
    juce::UndoManager um;
    Generator singer = song.addGenerator ("V", Generator::utauType, &um);
    Pattern pattern = singer.createPattern (&um, 8.0);

    std::vector<Note> ordered() const  { return singing::inSingingOrder (pattern.getNotes()); }
};

struct N
{
    double start, length;
    int pitch;
};

std::vector<BeatSpan> polyOf (const std::vector<N>& notes)
{
    Fixture f;

    for (const auto& n : notes)
        f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um);

    return singing::polyphonicSpans (f.ordered());
}

bool near (const BeatSpan& a, const BeatSpan& b)
{
    return std::abs (a.start - b.start) < 1.0e-9 && std::abs (a.end - b.end) < 1.0e-9;
}

bool spansAre (const std::vector<BeatSpan>& got, const std::vector<BeatSpan>& want)
{
    return got.size() == want.size() && std::equal (got.begin(), got.end(), want.begin(), near);
}

// How many notes sound at a beat, by the sync's rule read straight off the
// notes: a note sounds from its start until its end, or until the next note
// in singing order starts if that one follows on.
int soundingAt (const std::vector<Note>& ordered, double beat)
{
    int count = 0;

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        auto end = note.getStart() + note.getLength();

        if (i + 1 < ordered.size())
        {
            const auto& next = ordered[i + 1];

            if (note.getStart() < next.getStart() && end >= next.getStart() - singing::joinBeats)
                end = next.getStart();
        }

        if (beat >= note.getStart() && beat < end)
            ++count;
    }

    return count;
}

bool inside (const std::vector<BeatSpan>& spans, double beat)
{
    return std::any_of (spans.begin(), spans.end(), [beat] (const BeatSpan& s) { return beat >= s.start && beat < s.end; });
}
} // namespace

TEST_CASE ("Notes starting together sound together; notes started apart are sung one after the other", "[sing][chords]")
{
    // Two chords straight after each other: one stretch, not two.
    CHECK (spansAre (polyOf ({ { 0, 2, 60 }, { 0, 2, 64 }, { 0, 2, 67 }, { 2, 2, 62 }, { 2, 2, 65 }, { 2, 2, 69 } }),
                     { { 0.0, 4.0 } }));

    // A held bass under a tune: all of it.
    CHECK (spansAre (polyOf ({ { 0, 4, 48 }, { 0, 1, 67 }, { 1, 1, 69 }, { 2, 1, 71 }, { 3, 1, 72 } }), { { 0.0, 4.0 } }));

    // A chord, then a tune: only the chord.
    CHECK (spansAre (polyOf ({ { 0, 2, 60 }, { 0, 2, 64 }, { 0, 2, 67 }, { 2, 1, 69 }, { 3, 1, 67 } }), { { 0.0, 2.0 } }));

    // Overlapping but started apart, or strummed: the singer cuts each note
    // where the next one starts -- legato, one line.
    CHECK (polyOf ({ { 0, 2, 60 }, { 1, 2, 67 }, { 2.5, 1.5, 64 } }).empty());
    CHECK (polyOf ({ { 0, 2, 60 }, { 0.0625, 1.9375, 64 }, { 0.125, 1.875, 67 }, { 2, 2, 65 } }).empty());

    // A tune, touching or with a breath between.
    CHECK (polyOf ({ { 0, 1, 60 }, { 1, 1, 62 }, { 2.5, 1.5, 64 } }).empty());

    // A chord of two lengths: the short one stops, and so does the stretch.
    CHECK (spansAre (polyOf ({ { 0, 1, 60 }, { 0, 3, 67 } }), { { 0.0, 1.0 } }));

    // A note starting with the chord's top under a held one breaks the
    // chain only there: C is held, E is cut by G, G sounds over C until C ends.
    CHECK (spansAre (polyOf ({ { 0, 2, 60 }, { 0, 2, 64 }, { 1, 2, 67 } }), { { 0.0, 2.0 } }));
}

TEST_CASE ("The line also stops for the glide into a chord, which crosses voices", "[sing][chords]")
{
    Fixture f;
    f.pattern.addNote (1.0, 1.0, 62, 100, &f.um);   // a tune...
    f.pattern.addNote (2.0, 2.0, 60, 100, &f.um);   // ...into a chord, glided into from the 62
    f.pattern.addNote (2.0, 2.0, 64, 100, &f.um);
    f.pattern.addNote (2.0, 2.0, 67, 100, &f.um);
    f.pattern.addNote (4.0, 1.0, 69, 100, &f.um);   // and out of it again

    const auto ordered = f.ordered();
    const auto segments = singing::lineSegments (ordered, {}, 500.0);
    const auto chords = singing::polyphonicSpans (ordered);
    REQUIRE (spansAre (chords, { { 2.0, 4.0 } }));

    // The chord's bottom note glides in from the tune before the beat: that
    // glide is gone with the chord. The note after it keeps its own line.
    const auto& bottom = segments[1];
    REQUIRE (bottom.start == 2.0);
    REQUIRE (bottom.from < 2.0);
    CHECK (spansAre (singing::lineGaps (segments, chords), { { bottom.from, 4.0 } }));

    // A tune alone: no gaps at all.
    CHECK (singing::lineGaps (segments, {}).empty());
}

TEST_CASE ("The parts of a stroke clear of the chords", "[sing][chords]")
{
    const std::vector<BeatSpan> chords { { 1.0, 2.0 }, { 3.0, 4.0 } };

    CHECK (spansAre (singing::outsideSpans (0.0, 5.0, chords), { { 0.0, 1.0 }, { 2.0, 3.0 }, { 4.0, 5.0 } }));
    CHECK (spansAre (singing::outsideSpans (5.0, 0.0, chords, 0.1), { { 0.0, 0.9 }, { 2.1, 2.9 }, { 4.1, 5.0 } }));
    CHECK (singing::outsideSpans (1.2, 1.8, chords).empty());
    CHECK (spansAre (singing::outsideSpans (0.5, 0.5, chords), { { 0.5, 0.5 } }));
    CHECK (singing::outsideSpans (1.5, 1.5, chords).empty());
    CHECK (singing::outsideSpans (0.95, 0.95, chords, 0.1).empty());
    CHECK (spansAre (singing::outsideSpans (0.0, 5.0, {}), { { 0.0, 5.0 } }));
}

TEST_CASE ("A stroke over a chord leaves its drawn pitch as it was; putting it back to rest does not", "[sing][chords][controllers]")
{
    Fixture f;
    const auto pitch = Controller::singPitch;
    f.pattern.addNote (0.0, 1.0, 60, 100, &f.um);
    f.pattern.addNote (1.0, 2.0, 60, 100, &f.um);   // a chord from 1 to 3
    f.pattern.addNote (1.0, 2.0, 64, 100, &f.um);
    f.pattern.addNote (3.0, 1.0, 62, 100, &f.um);

    const auto chords = singing::polyphonicSpans (f.ordered());
    REQUIRE (spansAre (chords, { { 1.0, 3.0 } }));

    // A bend drawn while the part was a tune.
    f.pattern.replaceControllerSpan (pitch, 1.5, 2.5, { { 1.5, 1.0f }, { 2.0, 2.0f }, { 2.5, 1.0f } }, &f.um);
    const auto before = f.pattern.getControllerPoints (pitch);
    CHECK (singing::drawnPitchWithin (before, chords[0]));

    // Drawn across: either side changes, the chord does not.
    singing::drawPitchStroke (f.pattern, 0.0, 4.0, chords, [] (double) { return -1.0f; }, &f.um);
    const auto after = f.pattern.getControllerPoints (pitch);

    for (auto beat = 1.0; beat <= 3.0; beat += 1.0 / 128.0)
        CHECK_THAT (Pattern::valueOn (after, beat), WithinAbs (Pattern::valueOn (before, beat), 1.0e-6));

    CHECK_THAT (Pattern::valueOn (after, 0.5), WithinAbs (-1.0, 1.0e-6));
    CHECK_THAT (Pattern::valueOn (after, 3.5), WithinAbs (-1.0, 1.0e-6));

    // A click in it draws nothing.
    singing::drawPitchStroke (f.pattern, 2.0, 2.0, chords, [] (double) { return 5.0f; }, &f.um);
    CHECK (f.pattern.getControllerPoints (pitch).size() == after.size());

    // Put back to rest, it goes, chord and all.
    singing::drawPitchStroke (f.pattern, 0.0, 4.0, {}, [] (double) { return 0.0f; }, &f.um);
    f.pattern.removeControllerIfResting (pitch, &f.um);
    CHECK (! f.pattern.hasControllerPoints (pitch));
    CHECK (! singing::drawnPitchWithin (f.pattern.getControllerPoints (pitch), chords[0]));
}

TEST_CASE ("A chord with nothing drawn over it, or only a hair, bends nothing", "[sing][chords][controllers]")
{
    const BeatSpan chord { 1.0, 2.0 };

    CHECK (! singing::drawnPitchWithin ({}, chord));
    CHECK (! singing::drawnPitchWithin ({ { 0.0, 0.0f }, { 4.0, 0.0f } }, chord));
    CHECK (! singing::drawnPitchWithin ({ { 0.0, 0.001f }, { 4.0, 0.001f } }, chord));

    // Only beside it: at rest by the time it starts.
    CHECK (! singing::drawnPitchWithin ({ { 0.0, 2.0f }, { 0.5, 0.0f }, { 2.5, 0.0f }, { 3.0, 2.0f } }, chord));

    // A point inside, or a ramp running in.
    CHECK (singing::drawnPitchWithin ({ { 1.2, 0.0f }, { 1.5, 0.5f }, { 1.8, 0.0f } }, chord));
    CHECK (singing::drawnPitchWithin ({ { 0.0, 0.0f }, { 3.0, 3.0f } }, chord));
}

//==============================================================================
// Properties.

namespace
{
constexpr double unit = 1.0 / 16.0;
constexpr int maxSteps = 64;   // starts within 4 beats

rc::Gen<std::vector<N>> genNotes()
{
    // A few notes, chords and all. Notes start on an 8th so that starting
    // together is common; they last any number of 16ths up to two beats.
    return rc::gen::container<std::vector<N>> (rc::gen::map (
        rc::gen::tuple (rc::gen::inRange (0, maxSteps / 2), rc::gen::inRange (1, 33), rc::gen::inRange (48, 73)),
        [] (const std::tuple<int, int, int>& t)
        {
            return N { std::get<0> (t) * unit * 2.0, std::get<1> (t) * unit, std::get<2> (t) };
        }));
}
} // namespace

TEST_CASE ("Properties: the chords are exactly where two or more notes sound", "[sing][chords][properties]")
{
    const auto ok = rc::check ([]
    {
        const auto notes = *rc::gen::resize (8, genNotes());
        Fixture f;

        for (const auto& n : notes)
            f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um);

        const auto ordered = f.ordered();
        const auto chords = singing::polyphonicSpans (ordered);

        // In beat order, apart, and each of some length.
        for (size_t i = 0; i < chords.size(); ++i)
        {
            RC_ASSERT (chords[i].end > chords[i].start);

            if (i > 0)
                RC_ASSERT (chords[i].start > chords[i - 1].end);
        }

        // Every 1/64 of a beat (finer than any edge here) is in one exactly
        // when two or more notes sound there.
        for (auto step = 0; step < 8 * 64; ++step)
        {
            const auto beat = (step + 0.5) / 64.0;
            RC_ASSERT (inside (chords, beat) == (soundingAt (ordered, beat) >= 2));
        }
    });

    CHECK (ok);
}

TEST_CASE ("Properties: a tune has no chords, and its line is drawn whole", "[sing][chords][properties]")
{
    const auto ok = rc::check ([]
    {
        // Notes one after the other, overlapping the next by up to half
        // their length or not: never starting together.
        const auto lengths = *rc::gen::resize (10, rc::gen::container<std::vector<int>> (rc::gen::inRange (2, 17)));
        const auto overlaps = *rc::gen::container<std::vector<int>> (lengths.size(), rc::gen::inRange (0, 2));
        Fixture f;
        double at = 0.0;

        for (size_t i = 0; i < lengths.size(); ++i)
        {
            const auto length = lengths[i] * unit;
            f.pattern.addNote (at, overlaps[i] != 0 ? length * 1.5 : length, 60 + (int) i % 12, 100, &f.um);
            at += length;
        }

        RC_ASSERT (singing::polyphonicSpans (f.ordered()).empty());
    });

    CHECK (ok);
}

TEST_CASE ("Properties: a stroke changes nothing within the chords and all of itself outside them", "[sing][chords][properties]")
{
    const auto ok = rc::check ([]
    {
        Fixture f;
        const auto pitch = Controller::singPitch;

        // Chords anywhere, and a drawn pitch already there.
        const auto spanStarts = *rc::gen::resize (4, rc::gen::container<std::vector<int>> (rc::gen::inRange (0, 120)));
        std::vector<BeatSpan> chords;

        for (auto s : spanStarts)
            chords.push_back ({ s / 16.0, s / 16.0 + 0.25 + (s % 5) / 16.0 });

        std::sort (chords.begin(), chords.end(), [] (const BeatSpan& a, const BeatSpan& b) { return a.start < b.start; });

        // Overlapping ones joined, as polyphonicSpans gives them.
        std::vector<BeatSpan> joined;

        for (const auto& c : chords)
        {
            if (! joined.empty() && c.start <= joined.back().end)
                joined.back().end = std::max (joined.back().end, c.end);
            else
                joined.push_back (c);
        }

        const auto existing = *rc::gen::resize (32, rc::gen::container<std::vector<int>> (rc::gen::inRange (-12, 13)));

        for (size_t i = 0; i < existing.size(); ++i)
            f.pattern.replaceControllerSpan (pitch, i * 0.25, i * 0.25, { { i * 0.25, (float) existing[i] } }, &f.um);

        const auto before = f.pattern.getControllerPoints (pitch);
        const auto a = *rc::gen::inRange (0, 128) / 16.0, b = *rc::gen::inRange (0, 128) / 16.0;
        const auto value = (float) *rc::gen::inRange (-12, 13);

        singing::drawPitchStroke (f.pattern, a, b, joined, [value] (double) { return value; }, &f.um);
        const auto after = f.pattern.getControllerPoints (pitch);

        for (auto step = 0; step <= 8 * 128; ++step)
        {
            const auto beat = step / 128.0;

            if (inside (joined, beat) || std::any_of (joined.begin(), joined.end(), [beat] (const BeatSpan& s) { return beat == s.end; }))
                RC_ASSERT (std::abs (Pattern::valueOn (after, beat) - Pattern::valueOn (before, beat)) < 1.0e-5f);
            else if (beat >= std::min (a, b) && beat <= std::max (a, b)
                     && ! std::any_of (joined.begin(), joined.end(), [beat] (const BeatSpan& s)
                                       { return beat >= s.start - Pattern::spanPinBeats && beat <= s.end + Pattern::spanPinBeats; }))
                RC_ASSERT (std::abs (Pattern::valueOn (after, beat) - value) < 1.0e-5f);
        }
    });

    CHECK (ok);
}
