// A UTAU singer's part with chords in it.
//
// Which note carries on from which (model::singing::linksOf): notes starting
// together are a chord, and only its top note is on the sung line -- the
// line joins chord to chord top to top, a tune to a chord's top, and leaves a
// chord from its top. The rest of a chord is sung on its own. Notes that
// start apart are all on the line, however they overlap.
//
// Where several notes sound at once (model::singing::polyphonicSpans), the
// sung line is not drawn and the pitch tool leaves the drawn pitch there
// alone (model::singing::drawPitchStroke). "At once" is as the singer sings
// it, not as the notes overlap: a note the next one on the line follows on
// from is cut where that one starts (the sync gives it hasNext, and
// voice::utau::layoutNote ends its sound under the next one's head). The
// oracles below restate those rules from the note list itself, independent
// of the code under test.

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <rapidcheck.h>

#include "PropertyGenerators.h"
#include "TestDictionary.h"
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

// Whether a note is its chord's top: no note after it in singing order
// starts with it (a chord goes bottom up).
bool isTop (const std::vector<Note>& ordered, size_t i)
{
    return std::none_of (ordered.begin() + (long) i + 1, ordered.end(),
                         [&] (const Note& n) { return n.getStart() == ordered[i].getStart(); });
}

// The line's note after a top: the top of the chord (or the single note) with
// the next later start.
std::optional<size_t> lineNoteAfter (const std::vector<Note>& ordered, size_t i)
{
    std::optional<size_t> found;

    for (size_t j = 0; j < ordered.size(); ++j)
        if (ordered[j].getStart() > ordered[i].getStart() && isTop (ordered, j)
            && (! found || ordered[j].getStart() < ordered[*found].getStart()))
            found = j;

    return found;
}

// How many notes sound at a beat, by the sync's rule read straight off the
// notes: a note sounds from its start until its end -- or, if it is on the
// line, until the line's next note starts, if that one follows on.
int soundingAt (const std::vector<Note>& ordered, double beat)
{
    int count = 0;

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        auto end = note.getStart() + note.getLength();

        if (isTop (ordered, i))
            if (const auto next = lineNoteAfter (ordered, i))
                if (end >= ordered[*next].getStart() - singing::joinBeats)
                    end = ordered[*next].getStart();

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

namespace
{
// Each note's links as (pitch of the note it carries on from, into), -1 for
// none, in singing order -- easier to read than indices.
std::vector<std::pair<int, int>> joinsOf (const std::vector<N>& notes)
{
    Fixture f;

    for (const auto& n : notes)
        f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um);

    const auto ordered = f.ordered();
    const auto links = singing::linksOf (ordered);
    std::vector<std::pair<int, int>> joins;

    for (const auto& link : links)
        joins.push_back ({ link.previous ? ordered[*link.previous].getPitch() : -1,
                           link.next ? ordered[*link.next].getPitch() : -1 });

    return joins;
}

using Joins = std::vector<std::pair<int, int>>;
} // namespace

TEST_CASE ("Chords join the line at their top; the rest of a chord is sung on its own", "[sing][chords]")
{
    // Chord to chord: top to top. The voices under the top start and end alone.
    CHECK (joinsOf ({ { 0, 2, 60 }, { 0, 2, 64 }, { 0, 2, 67 }, { 2, 2, 62 }, { 2, 2, 65 }, { 2, 2, 69 } })
           == Joins { { -1, -1 }, { -1, -1 }, { -1, 69 }, { -1, -1 }, { -1, -1 }, { 67, -1 } });

    // A tune into a chord: into its top.
    CHECK (joinsOf ({ { 0, 1, 62 }, { 1, 2, 60 }, { 1, 2, 64 }, { 1, 2, 67 } })
           == Joins { { -1, 67 }, { -1, -1 }, { -1, -1 }, { 62, -1 } });

    // A chord into a tune: from its top.
    CHECK (joinsOf ({ { 0, 2, 60 }, { 0, 2, 64 }, { 0, 2, 67 }, { 2, 1, 69 }, { 3, 1, 67 } })
           == Joins { { -1, -1 }, { -1, -1 }, { -1, 69 }, { 67, 67 }, { 69, -1 } });

    // A held bass starting with a tune: the tune is the line, the bass alone.
    CHECK (joinsOf ({ { 0, 4, 48 }, { 0, 1, 67 }, { 1, 1, 69 } }) == Joins { { -1, -1 }, { -1, 69 }, { 67, -1 } });

    // Started apart, however they overlap: one line, as before.
    CHECK (joinsOf ({ { 0, 2, 60 }, { 1, 2, 67 }, { 2.5, 1.5, 64 } }) == Joins { { -1, 67 }, { 60, 64 }, { 67, -1 } });
    CHECK (joinsOf ({ { 0, 2, 60 }, { 0.0625, 1.9375, 64 }, { 0.125, 1.875, 67 } })
           == Joins { { -1, 64 }, { 60, 67 }, { 64, -1 } });

    // A breath breaks the line, chord or not; the notes either side are
    // still its neighbours for a scoop or an overshoot.
    Fixture f;
    f.pattern.addNote (0.0, 1.0, 60, 100, &f.um);
    f.pattern.addNote (0.0, 1.0, 67, 100, &f.um);
    f.pattern.addNote (2.0, 1.0, 64, 100, &f.um);
    f.pattern.addNote (2.0, 1.0, 72, 100, &f.um);
    const auto links = singing::linksOf (f.ordered());
    CHECK ((! links[1].next && ! links[3].previous));
    CHECK ((links[1].after == size_t (3) && links[3].before == size_t (1)));
    CHECK ((! links[0].before && ! links[0].after && ! links[0].onLine));
    CHECK ((! links[2].before && ! links[2].after && ! links[2].onLine));
}

TEST_CASE ("A chord's top takes its lyric from the line; the voices under it start a phrase", "[sing][chords]")
{
    Fixture f;
    f.pattern.addNote (0.0, 1.0, 62, 100, &f.um).setLyric ("a", &f.um);
    f.pattern.addNote (1.0, 1.0, 60, 100, &f.um).setLyric ("ka", &f.um);
    f.pattern.addNote (1.0, 1.0, 67, 100, &f.um).setLyric ("ki", &f.um);
    f.pattern.addNote (2.0, 1.0, 59, 100, &f.um).setLyric ("ku", &f.um);
    f.pattern.addNote (2.0, 1.0, 65, 100, &f.um).setLyric ("ke", &f.um);

    const auto ordered = f.ordered();
    CHECK (singing::previousLyricOf (ordered, 0).isEmpty());
    CHECK (singing::previousLyricOf (ordered, 1).isEmpty());          // ka, under ki
    CHECK (singing::previousLyricOf (ordered, 2) == "a");             // ki, the top
    CHECK (singing::previousLyricOf (ordered, 3).isEmpty());          // ku, under ke
    CHECK (singing::previousLyricOf (ordered, 4) == "ki");            // ke, top to top
}

TEST_CASE ("The line glides into a chord's top, and out of it from the top", "[sing][chords]")
{
    Fixture f;
    f.pattern.addNote (1.0, 1.0, 62, 100, &f.um);   // a tune...
    f.pattern.addNote (2.0, 2.0, 60, 100, &f.um);   // ...into a chord, glided into at its top
    f.pattern.addNote (2.0, 2.0, 64, 100, &f.um);
    f.pattern.addNote (2.0, 2.0, 67, 100, &f.um);
    f.pattern.addNote (4.0, 1.0, 69, 100, &f.um);   // and out of it again

    const auto ordered = f.ordered();
    const singing::LineVoice voice;
    const auto segments = singing::lineSegments (ordered, voice, 500.0);
    REQUIRE (spansAre (singing::polyphonicSpans (ordered), { { 2.0, 4.0 } }));

    // A segment for each note on the line: 62, the chord's top, 69.
    REQUIRE (segments.size() == 3);
    CHECK (segments[1].shape.midi == 67.0);
    CHECK (segments[1].shape.fromMidi == 62.0);
    CHECK (segments[2].shape.fromMidi == 67.0);
    CHECK (segments[0].to == segments[1].from);

    // The glide into the chord, ahead of it, rises from 62 to the top, 67 --
    // never down towards the chord's bottom note.
    REQUIRE (segments[1].from < 2.0);
    double last = 0.0;

    for (auto beat = segments[1].from; beat < 2.0; beat += 1.0 / 256.0)
    {
        const auto pitch = singing::linePitchAt (segments, beat, 500.0, false);
        REQUIRE (pitch.has_value());
        CHECK (*pitch >= 62.0 - 1.0e-6);
        CHECK (*pitch <= 67.0 + 1.0e-6);
        CHECK (*pitch >= last - 1.0e-6);
        last = *pitch;
    }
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
    const auto ok = rc::check ("Properties: the chords are exactly where two or more notes sound", []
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
    const auto ok = rc::check ("Properties: a tune has no chords, and its line is drawn whole", []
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
    const auto ok = rc::check ("Properties: a stroke changes nothing within the chords and all of itself outside them", []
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

//==============================================================================
// The line's links, and a tune left exactly as it was.

namespace
{
// A tune: notes one after the other, overlapping the next or leaving a breath
// before it, never two starting together.
rc::Gen<std::vector<N>> genTune()
{
    return rc::gen::map (rc::gen::container<std::vector<std::tuple<int, int, int>>> (
                             rc::gen::tuple (rc::gen::inRange (1, 17), rc::gen::inRange (-4, 9), rc::gen::inRange (48, 73))),
                         [] (const std::vector<std::tuple<int, int, int>>& steps)
                         {
                             std::vector<N> notes;
                             double at = 0.0;

                             // A step to the next start, and a length from it that may
                             // reach past it, stop on it, or stop short of it.
                             for (const auto& [step, over, pitch] : steps)
                             {
                                 notes.push_back ({ at, juce::jmax (1, step + over) * unit, pitch });
                                 at += step * unit;
                             }

                             return notes;
                         });
}

// The line as it was drawn before chords were joined at their top: every
// note in singing order a segment, its neighbours the notes either side. A
// copy kept as the oracle that a tune's line has not moved.
std::vector<singing::LineSegment> tuneLineAsItWas (const std::vector<Note>& ordered, const singing::LineVoice& voice,
                                                   double msPerBeat)
{
    std::vector<singing::LineSegment> segments;

    for (size_t i = 0; i < ordered.size(); ++i)
    {
        const auto& note = ordered[i];
        carve::voice::sung::Shape shape;
        shape.midi = note.getPitch();
        shape.glideMs = juce::jlimit (0.0, 200.0, voice.portamentoMs + note.getSingParam (Note::SingParam::portamento));
        shape.vibrato = juce::jlimit (0.0, 100.0, voice.vibrato + note.getSingParam (Note::SingParam::vibrato));
        shape.vibratoHz = voice.vibratoRate;
        shape.snap = voice.snap;
        shape.overshoot = voice.overshoot;
        shape.scoop = voice.scoop;
        shape.lengthMs = note.getLength() * msPerBeat;

        if (i > 0)
            shape.beforeMidi = ordered[i - 1].getPitch();

        if (i + 1 < ordered.size())
            shape.afterMidi = ordered[i + 1].getPitch();

        double leadBeats = 0.0;

        if (i > 0 && singing::followsOn (ordered[i - 1].getStart(), ordered[i - 1].getLength(), note.getStart()))
        {
            shape.fromMidi = ordered[i - 1].getPitch();
            leadBeats = carve::voice::sung::leadMsOf (shape) / msPerBeat;
        }

        segments.push_back ({ note.getStart() - leadBeats, note.getStart() + note.getLength(), note.getStart(), shape });
    }

    for (size_t i = 0; i + 1 < segments.size(); ++i)
        if (segments[i + 1].shape.fromMidi)
            segments[i].shape.handoverMs = (segments[i + 1].from - segments[i].start) * msPerBeat;

    for (size_t i = 0; i + 1 < segments.size(); ++i)
        segments[i].to = juce::jmax (segments[i].from, juce::jmin (segments[i].to, segments[i + 1].from));

    return segments;
}

bool sameShape (const carve::voice::sung::Shape& a, const carve::voice::sung::Shape& b)
{
    return a.midi == b.midi && a.fromMidi == b.fromMidi && a.glideMs == b.glideMs && a.vibrato == b.vibrato
           && a.vibratoHz == b.vibratoHz && a.snap == b.snap && a.overshoot == b.overshoot && a.scoop == b.scoop
           && a.lengthMs == b.lengthMs && a.beforeMidi == b.beforeMidi && a.afterMidi == b.afterMidi
           && a.handoverMs == b.handoverMs;
}
} // namespace

TEST_CASE ("Properties: in a tune every note's neighbours are the notes either side, as before", "[sing][chords][properties]")
{
    const auto ok = rc::check ("Properties: in a tune every note's neighbours are the notes either side, as before", []
    {
        const auto notes = *rc::gen::resize (12, genTune());
        Fixture f;

        for (const auto& n : notes)
            f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um);

        const auto ordered = f.ordered();
        const auto links = singing::linksOf (ordered);
        RC_ASSERT (links.size() == ordered.size());

        for (size_t i = 0; i < ordered.size(); ++i)
        {
            const auto follows = i > 0 && singing::followsOn (ordered[i - 1].getStart(), ordered[i - 1].getLength(),
                                                              ordered[i].getStart());
            const auto followed = i + 1 < ordered.size()
                                  && singing::followsOn (ordered[i].getStart(), ordered[i].getLength(),
                                                         ordered[i + 1].getStart());

            RC_ASSERT (links[i].onLine);
            RC_ASSERT (links[i].previous == (follows ? std::optional<size_t> (i - 1) : std::nullopt));
            RC_ASSERT (links[i].next == (followed ? std::optional<size_t> (i + 1) : std::nullopt));
            RC_ASSERT (links[i].before == (i > 0 ? std::optional<size_t> (i - 1) : std::nullopt));
            RC_ASSERT (links[i].after == (i + 1 < ordered.size() ? std::optional<size_t> (i + 1) : std::nullopt));
        }

        // The sung line, bit for bit, at any voice.
        singing::LineVoice voice;
        voice.portamentoMs = *rc::gen::inRange (0, 201);
        voice.vibrato = *rc::gen::inRange (0, 101);
        voice.overshoot = *rc::gen::inRange (0, 101);
        voice.scoop = *rc::gen::inRange (0, 101);
        const auto msPerBeat = 60000.0 / *rc::gen::inRange (60, 200);

        const auto now = singing::lineSegments (ordered, voice, msPerBeat);
        const auto was = tuneLineAsItWas (ordered, voice, msPerBeat);
        RC_ASSERT (now.size() == was.size());

        for (size_t i = 0; i < now.size(); ++i)
        {
            RC_ASSERT (now[i].from == was[i].from);
            RC_ASSERT (now[i].to == was[i].to);
            RC_ASSERT (now[i].start == was[i].start);
            RC_ASSERT (sameShape (now[i].shape, was[i].shape));
        }
    });

    CHECK (ok);
}

TEST_CASE ("Properties: the line is the chords' tops and the lone notes, in order, and nothing else is joined", "[sing][chords][properties]")
{
    const auto ok = rc::check ("Properties: the line is the chords' tops and the lone notes, in order, and nothing else is joined", []
    {
        const auto notes = *rc::gen::resize (10, genNotes());
        Fixture f;

        for (const auto& n : notes)
            f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um);

        const auto ordered = f.ordered();
        const auto links = singing::linksOf (ordered);
        std::vector<size_t> line;

        for (size_t i = 0; i < ordered.size(); ++i)
        {
            const auto& link = links[i];

            // On the line exactly when it is its chord's top (or in no chord),
            // and then the highest of the notes starting with it.
            RC_ASSERT (link.onLine == isTop (ordered, i));

            if (! link.onLine)
            {
                RC_ASSERT (! link.previous && ! link.next && ! link.before && ! link.after);
                continue;
            }

            for (const auto& other : ordered)
                if (other.getStart() == ordered[i].getStart())
                    RC_ASSERT (other.getPitch() <= ordered[i].getPitch());

            line.push_back (i);
        }

        // The line's neighbours are each other, in order; a join is a
        // neighbour that follows on, both ways.
        for (size_t k = 0; k < line.size(); ++k)
        {
            const auto& link = links[line[k]];
            RC_ASSERT (link.before == (k > 0 ? std::optional<size_t> (line[k - 1]) : std::nullopt));
            RC_ASSERT (link.after == (k + 1 < line.size() ? std::optional<size_t> (line[k + 1]) : std::nullopt));
            RC_ASSERT (link.after == lineNoteAfter (ordered, line[k]));

            if (k + 1 < line.size())
            {
                const auto& a = ordered[line[k]];
                const auto& b = ordered[line[k + 1]];
                const auto joined = singing::followsOn (a.getStart(), a.getLength(), b.getStart());
                RC_ASSERT (link.next.has_value() == joined);
                RC_ASSERT (links[line[k + 1]].previous.has_value() == joined);
            }
            else
            {
                RC_ASSERT (! link.next);
            }
        }

        // The line drawn is one segment a line note, each with the note it
        // glides from.
        const auto segments = singing::lineSegments (ordered, {}, 500.0);
        RC_ASSERT (segments.size() == line.size());

        for (size_t k = 0; k < line.size(); ++k)
        {
            RC_ASSERT (segments[k].start == ordered[line[k]].getStart());
            RC_ASSERT (segments[k].shape.midi == (double) ordered[line[k]].getPitch());
            const auto from = links[line[k]].previous;
            RC_ASSERT (segments[k].shape.fromMidi
                       == (from ? std::optional<double> (ordered[*from].getPitch()) : std::nullopt));
        }
    });

    CHECK (ok);
}

TEST_CASE ("Properties: an English tune's recordings are placed as before", "[sing][chords][properties][arpasing]")
{
    carve::tests::useTestDictionary();

    const auto ok = rc::check ("Properties: an English tune's recordings are placed as before", []
    {
        const auto notes = *rc::gen::resize (10, genTune());
        const char* words[] = { "hello", "world", "+", "ball", "sing", "a", "", "time" };
        Fixture f;

        for (const auto& n : notes)
            f.pattern.addNote (n.start, n.length, n.pitch, 100, &f.um)
                .setLyric (words[*rc::gen::inRange (0, (int) std::size (words))], &f.um);

        const auto ordered = f.ordered();
        std::vector<carve::voice::arpasing::SungNote> sung, plain;

        for (size_t i = 0; i < ordered.size(); ++i)
        {
            const auto& n = ordered[i];
            sung.push_back ({ n.getLyric(), n.getStart() * 500.0, n.getLength() * 500.0, false });
            plain.push_back ({ n.getLyric(), n.getStart() * 500.0, n.getLength() * 500.0,
                               i > 0 && singing::followsOn (ordered[i - 1].getStart(), ordered[i - 1].getLength(), n.getStart()) });
        }

        RC_ASSERT (singing::arpasingPhonesFor (sung, singing::linksOf (ordered)) == carve::voice::arpasing::phonesFor (plain));
    });

    CHECK (ok);
}

TEST_CASE ("An English chord: its top carries the word on, the voices under it sing theirs alone", "[sing][chords][arpasing]")
{
    using carve::voice::arpasing::SungNote;
    carve::tests::useTestDictionary();
    Fixture f;
    f.pattern.addNote (0.0, 1.0, 62, 100, &f.um).setLyric ("hello", &f.um);
    f.pattern.addNote (1.0, 1.0, 60, 100, &f.um).setLyric ("ball", &f.um);
    f.pattern.addNote (1.0, 1.0, 67, 100, &f.um).setLyric ("+", &f.um);

    const auto ordered = f.ordered();
    std::vector<SungNote> sung;

    for (const auto& n : ordered)
        sung.push_back ({ n.getLyric(), n.getStart() * 500.0, n.getLength() * 500.0, false });

    const auto phones = singing::arpasingPhonesFor (sung, singing::linksOf (ordered));
    REQUIRE (phones.size() == 3);

    // The top carries hello on from 62, as a tune of the two would; ball is
    // sung as it would be with nothing around it.
    const auto line = carve::voice::arpasing::phonesFor ({ sung[0], { "+", 500.0, 500.0, true } });
    CHECK (phones[0] == line.front());
    CHECK (phones[2] == line.back());
    CHECK (phones[1] == carve::voice::arpasing::phonesFor ({ sung[1] }).front());
    CHECK (! phones[0].phones.empty());
    CHECK (! phones[1].phones.empty());
    CHECK (! phones[2].phones.empty());

    // Not as the order alone had it, ball between hello and its "+".
    std::vector<SungNote> asOrdered { sung[0], sung[1], sung[2] };
    asOrdered[1].followsOn = asOrdered[2].followsOn = false;
    asOrdered[1].followsOn = true;
    CHECK (phones[1] != carve::voice::arpasing::phonesFor (asOrdered)[1]);
}
