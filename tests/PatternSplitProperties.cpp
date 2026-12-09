// Cutting a pattern placement (model::patternsplit::splitClip) and folding
// identical patterns back together (mergeIdenticalPatterns).
//
// The promise both make is that the song sounds the same afterwards. What a
// song plays is computed here the way the sync does it (sync/ClipContent.cpp,
// wantedNotesFor): each placement repeats its pattern from the placement's
// start and cuts it off at the placement's end. The one thing a cut does
// change is that a note held across it is struck again there, so the
// comparison is of which notes sound in each sixteenth and of every note-on
// away from a cut, with the note-ons at a cut allowed to be more.
//
// Written against RapidCheck's rc::check(), like SongTimeProperties.cpp.

#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <rapidcheck.h>

#include "ModelAssertions.h"
#include "SoundedNotes.h"
#include "model/PatternSplit.h"

using namespace carve::model;
using Catch::Matchers::WithinAbs;

namespace
{

constexpr double cell = 0.25;          // the grid notes are generated on
using carve::test::cellOf;
using carve::test::occupancy;
using carve::test::onsets;
using carve::test::soundedBy;

struct Fixture
{
    Song song = Song::create ("Split");
    juce::UndoManager um;
    Generator synth = song.addGenerator ("Synth", Generator::synthType, nullptr);
};

// A pattern on the sixteenth grid with every note inside it, which is all the
// piano roll and an import can make.
Pattern genPattern (Generator& generator, juce::UndoManager* um)
{
    const auto lengthCells = *rc::gen::inRange (1, 33);
    auto pattern = generator.addPattern ("Pt1", lengthCells * cell, um);
    const auto count = *rc::gen::inRange (0, 9);

    for (int i = 0; i < count; ++i)
    {
        const auto startCell = *rc::gen::inRange (0, lengthCells);
        const auto lengthInCells = *rc::gen::inRange (1, lengthCells - startCell + 1);
        pattern.addNote (startCell * cell, lengthInCells * cell, *rc::gen::inRange (58, 62),
                         *rc::gen::element (64, 100), um);
    }

    if (*rc::gen::arbitrary<bool>())
        pattern.replaceControllerPoints (Pattern::Controller::pitchBend, 0.0, pattern.getLengthBeats(),
                                         { { 0.0, 0.0f }, { pattern.getLengthBeats(), 1.0f } }, um);

    return pattern;
}

} // namespace

TEST_CASE ("A split placement sounds what it did, struck again only at its cuts", "[model][split]")
{
    REQUIRE (rc::check ("splitClip keeps every note in place", [] {
        Fixture f;
        auto pattern = genPattern (f.synth, nullptr);
        auto playlist = f.song.getPlaylist();

        ClipPlacement placement;
        placement.transpose = *rc::gen::inRange (-2, 3);

        if (*rc::gen::arbitrary<bool>())
            placement.length = *rc::gen::inRange (1, 97) * cell;

        const auto clipStart = *rc::gen::inRange (0, 16) * cell;
        auto clip = playlist.addClip (f.synth, pattern, clipStart, placement, nullptr);
        const auto clipLength = clip.getLength (pattern.getLengthBeats());

        std::vector<double> cuts;
        const auto numCuts = *rc::gen::inRange (1, 5);

        for (int i = 0; i < numCuts; ++i)
            cuts.push_back (clipStart + *rc::gen::inRange (-2, (int) (clipLength / cell) + 3) * cell);

        const auto before = soundedBy (f.song, f.synth);
        const auto original = f.song.state.createCopy();

        const auto offered = patternsplit::wouldSplit (f.song, clip, cuts);

        f.um.beginNewTransaction();
        const auto result = patternsplit::splitClip (f.song, clip, cuts, &f.um);
        RC_ASSERT (offered == result.has_value());
        carve::test::requireNoModelProblems (f.song);

        const auto anyInside = std::any_of (cuts.begin(), cuts.end(), [&] (double c)
        {
            return c > clipStart + 1.0e-6 && c < clipStart + clipLength - 1.0e-6;
        });

        RC_ASSERT (result.has_value() == anyInside);

        if (! result)
        {
            RC_ASSERT (f.song.state.isEquivalentTo (original));
            return;
        }

        // The pieces tile the placement exactly.
        auto at = clipStart;

        for (const auto& piece : result->clips)
        {
            const auto piecePattern = f.synth.findPattern (piece.getPatternId());
            RC_ASSERT (piecePattern.has_value());
            RC_ASSERT (std::abs (piece.getStart() - at) < 1.0e-6);
            RC_ASSERT (piece.getTranspose() == placement.transpose);
            at += piece.getLength (piecePattern->getLengthBeats());
        }

        RC_ASSERT (std::abs (at - (clipStart + clipLength)) < 1.0e-6);

        const auto after = soundedBy (f.song, f.synth);
        RC_ASSERT (occupancy (after) == occupancy (before));

        const auto onsetsBefore = onsets (before), onsetsAfter = onsets (after);
        const auto isCut = [&] (long long c)
        {
            return std::any_of (cuts.begin(), cuts.end(), [c] (double b) { return cellOf (b) == c; });
        };

        for (const auto& [key, count] : onsetsAfter)
        {
            const auto was = onsetsBefore.count (key) > 0 ? onsetsBefore.at (key) : 0;
            const auto holds = isCut (std::get<2> (key)) ? count >= was : count == was;
            RC_ASSERT (holds);
        }

        for (const auto& [key, count] : onsetsBefore)
            RC_ASSERT (onsetsAfter.count (key) > 0);

        // One undo puts the document back as it was.
        f.um.undo();
        RC_ASSERT (f.song.state.isEquivalentTo (original));
    }));
}

TEST_CASE ("Cutting where a repeat starts makes no pattern", "[model][split]")
{
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 4.0, nullptr);
    pattern.addNote (0.0, 1.0, 60, 100, nullptr);

    auto playlist = f.song.getPlaylist();
    ClipPlacement placement;
    placement.length = 16.0;
    auto clip = playlist.addClip (f.synth, pattern, 0.0, placement, nullptr);

    const auto result = patternsplit::splitClip (f.song, clip, { 8.0 }, &f.um);
    REQUIRE (result.has_value());
    CHECK (result->createdPatterns.empty());
    CHECK_FALSE (result->removedSource);
    REQUIRE (result->clips.size() == 2);
    CHECK (result->clips[0].getPatternId() == pattern.getId());
    CHECK (result->clips[1].getPatternId() == pattern.getId());
    CHECK_THAT (result->clips[0].getLength (4.0), WithinAbs (8.0, 1.0e-9));
    CHECK_THAT (result->clips[1].getStart(), WithinAbs (8.0, 1.0e-9));
    CHECK (f.synth.getNumPatterns() == 1);
}

TEST_CASE ("A pattern cut at its only placement becomes the two pieces", "[model][split]")
{
    Fixture f;
    auto keep = f.synth.addPattern ("Ke1", 4.0, nullptr);
    auto pattern = f.synth.addPattern ("Ba1", 8.0, nullptr);
    auto held = pattern.addNote (2.0, 4.0, 60, 100, nullptr);   // across the cut at 4
    held.setLyric (juce::CharPointer_UTF8 ("ら"), nullptr);

    auto playlist = f.song.getPlaylist();
    auto clip = playlist.addClip (f.synth, pattern, 0.0, nullptr);

    const auto result = patternsplit::splitClip (f.song, clip, { 4.0 }, &f.um);
    REQUIRE (result.has_value());
    CHECK (result->removedSource);
    REQUIRE (result->createdPatterns.size() == 2);

    // In order after the one they came from, which is gone, so after "Ke1".
    const auto patterns = f.synth.getPatterns();
    REQUIRE (patterns.size() == 3);
    CHECK (patterns[0].getId() == keep.getId());
    CHECK (patterns[1].getId() == result->createdPatterns[0].getId());
    CHECK (patterns[2].getId() == result->createdPatterns[1].getId());

    const auto head = result->createdPatterns[0].getNotes();
    const auto tail = result->createdPatterns[1].getNotes();
    REQUIRE (head.size() == 1);
    REQUIRE (tail.size() == 1);
    CHECK_THAT (head[0].getStart(), WithinAbs (2.0, 1.0e-9));
    CHECK_THAT (head[0].getLength(), WithinAbs (2.0, 1.0e-9));
    CHECK_THAT (tail[0].getStart(), WithinAbs (0.0, 1.0e-9));
    CHECK_THAT (tail[0].getLength(), WithinAbs (2.0, 1.0e-9));
    CHECK (head[0].getLyric() == held.getLyric());
    CHECK (tail[0].getLyric() == held.getLyric());
}

TEST_CASE ("A pattern still placed elsewhere stays when one placement is cut", "[model][split]")
{
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 8.0, nullptr);
    auto playlist = f.song.getPlaylist();
    auto clip = playlist.addClip (f.synth, pattern, 0.0, nullptr);
    playlist.addClip (f.synth, pattern, 8.0, nullptr);

    const auto result = patternsplit::splitClip (f.song, clip, { 4.0 }, &f.um);
    REQUIRE (result.has_value());
    CHECK_FALSE (result->removedSource);
    CHECK (f.synth.findPattern (pattern.getId()).has_value());
    CHECK (f.synth.getNumPatterns() == 3);
}

TEST_CASE ("A curve keeps its value across a cut", "[model][split]")
{
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 8.0, nullptr);
    pattern.replaceControllerPoints (Pattern::Controller::pitchBend, 0.0, 8.0,
                                     { { 0.0, -1.0f }, { 8.0, 1.0f } }, nullptr);
    auto clip = f.song.getPlaylist().addClip (f.synth, pattern, 0.0, nullptr);

    const auto result = patternsplit::splitClip (f.song, clip, { 2.0 }, &f.um);
    REQUIRE (result.has_value());
    REQUIRE (result->createdPatterns.size() == 2);

    const auto& head = result->createdPatterns[0];
    const auto& tail = result->createdPatterns[1];
    CHECK_THAT (head.getControllerValue (Pattern::Controller::pitchBend, 1.0), WithinAbs (-0.75, 1.0e-6));
    CHECK_THAT (head.getControllerValue (Pattern::Controller::pitchBend, 2.0), WithinAbs (-0.5, 1.0e-6));
    CHECK_THAT (tail.getControllerValue (Pattern::Controller::pitchBend, 0.0), WithinAbs (-0.5, 1.0e-6));
    CHECK_THAT (tail.getControllerValue (Pattern::Controller::pitchBend, 6.0), WithinAbs (1.0, 1.0e-6));
}

TEST_CASE ("A loop written out longhand folds back into one pattern", "[model][split]")
{
    REQUIRE (rc::check ("cut every bar and merged, a repeated bar is one pattern", [] {
        Fixture f;
        const auto bars = *rc::gen::inRange (1, 9);
        auto pattern = f.synth.addPattern ("Ba1", bars * 4.0, nullptr);
        const auto numNotes = *rc::gen::inRange (0, 5);

        for (int i = 0; i < numNotes; ++i)
        {
            const auto start = *rc::gen::inRange (0, 16) * cell;
            const auto length = *rc::gen::inRange (1, (int) ((4.0 - start) / cell) + 1) * cell;
            const auto pitch = *rc::gen::inRange (40, 80);

            for (int bar = 0; bar < bars; ++bar)
                pattern.addNote (bar * 4.0 + start, length, pitch, 100, nullptr);
        }

        auto clip = f.song.getPlaylist().addClip (f.synth, pattern, 0.0, nullptr);
        const auto before = soundedBy (f.song, f.synth);

        std::vector<double> cuts;

        for (int bar = 1; bar < bars; ++bar)
            cuts.push_back (bar * 4.0);

        f.um.beginNewTransaction();
        const auto split = patternsplit::splitClip (f.song, clip, cuts, &f.um);
        RC_ASSERT (split.has_value() == (bars > 1));
        patternsplit::mergeIdenticalPatterns (f.song, f.synth, split ? split->createdPatterns : std::vector<Pattern> {}, &f.um);
        carve::test::requireNoModelProblems (f.song);

        RC_ASSERT (f.synth.getNumPatterns() == 1);
        RC_ASSERT (f.song.getPlaylist().getNumClips() == bars);
        RC_ASSERT (occupancy (soundedBy (f.song, f.synth)) == occupancy (before));
        RC_ASSERT (onsets (soundedBy (f.song, f.synth)) == onsets (before));
    }));
}

TEST_CASE ("Patterns compare by what they play, not by how they were written", "[model][split]")
{
    Fixture f;
    auto a = f.synth.addPattern ("A", 4.0, nullptr);
    auto b = f.synth.addPattern ("B", 4.0, nullptr);

    a.addNote (0.0, 1.0, 60, 100, nullptr);
    a.addNote (1.0, 1.0, 62, 100, nullptr);
    b.addNote (1.0, 1.0, 62, 100, nullptr);
    b.addNote (0.0, 1.0, 60, 100, nullptr);
    CHECK (patternsplit::haveSameContent (a, b));

    b.getNote (0).setLyric ("la", nullptr);
    CHECK_FALSE (patternsplit::haveSameContent (a, b));
    b.getNote (0).setLyric ({}, nullptr);
    CHECK (patternsplit::haveSameContent (a, b));

    b.setLengthBeats (8.0, nullptr);
    CHECK_FALSE (patternsplit::haveSameContent (a, b));
}

TEST_CASE ("Merging leaves alone the patterns it was not given", "[model][split]")
{
    Fixture f;
    auto original = f.synth.addPattern ("Ba1", 4.0, nullptr);
    original.addNote (0.0, 1.0, 60, 100, nullptr);
    auto clone = f.synth.duplicatePattern (original, nullptr);
    auto piece = f.synth.duplicatePattern (original, nullptr);
    auto clip = f.song.getPlaylist().addClip (f.synth, piece, 0.0, nullptr);

    CHECK (patternsplit::mergeIdenticalPatterns (f.song, f.synth, { piece }, &f.um) == 0);
    CHECK (f.synth.getNumPatterns() == 3);

    auto second = f.synth.duplicatePattern (piece, nullptr);
    f.song.getPlaylist().addClip (f.synth, second, 4.0, nullptr);
    CHECK (patternsplit::mergeIdenticalPatterns (f.song, f.synth, { piece, second }, &f.um) == 1);
    CHECK (f.synth.findPattern (clone.getId()).has_value());
    CHECK_FALSE (f.synth.findPattern (second.getId()).has_value());

    for (const auto& c : f.song.getPlaylist().getClips())
        CHECK (c.getPatternId() == piece.getId());

    CHECK (clip.getPatternId() == piece.getId());
}

TEST_CASE ("A split that would make more than maxPieces placements is refused", "[model][split]")
{
    // A cut inside every other repeat makes three placements per cut,
    // so the cuts are well under maxPieces and the placements are not
    // (spec/midiimport.qnt, splitPieces).
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 1.0, nullptr);
    pattern.addNote (0.0, 0.5, 60, 100, nullptr);

    ClipPlacement placement;
    placement.length = 2000.0;
    auto clip = f.song.getPlaylist().addClip (f.synth, pattern, 0.0, placement, nullptr);

    std::vector<double> cuts;

    for (int repeat = 0; repeat < 800; repeat += 2)   // ~400 cuts, ~1200 placements
        cuts.push_back (repeat + 0.5);

    REQUIRE (cuts.size() < (size_t) patternsplit::maxPieces);
    const auto original = f.song.state.createCopy();

    CHECK_FALSE (patternsplit::splitClip (f.song, clip, cuts, &f.um).has_value());
    CHECK (f.song.state.isEquivalentTo (original));
}

TEST_CASE ("A bend that jumps still jumps after a cut before it", "[model][split]")
{
    // spec/midiimport.qnt, curveSplit: no point is pinned at the start of a
    // piece the curve has not reached yet, or the rest would ramp into it.
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 8.0, nullptr);
    pattern.replaceControllerPoints (Pattern::Controller::pitchBend, 0.0, 8.0, { { 5.0, 0.5f } }, nullptr);
    auto clip = f.song.getPlaylist().addClip (f.synth, pattern, 0.0, nullptr);

    const auto result = patternsplit::splitClip (f.song, clip, { 2.0, 4.0 }, &f.um);
    REQUIRE (result.has_value());
    REQUIRE (result->createdPatterns.size() == 3);

    const auto& first = result->createdPatterns[0];
    const auto& middle = result->createdPatterns[1];
    const auto& last = result->createdPatterns[2];

    // Pieces the bend never reaches have no curve at all.
    CHECK_FALSE (first.hasControllerPoints (Pattern::Controller::pitchBend));
    CHECK_FALSE (middle.hasControllerPoints (Pattern::Controller::pitchBend));

    // And the last is at rest until the jump, a beat in.
    CHECK_THAT (last.getControllerValue (Pattern::Controller::pitchBend, 0.5), WithinAbs (0.0, 1.0e-6));
    CHECK_THAT (last.getControllerValue (Pattern::Controller::pitchBend, 0.99), WithinAbs (0.0, 1.0e-6));
    CHECK_THAT (last.getControllerValue (Pattern::Controller::pitchBend, 1.0), WithinAbs (0.5, 1.0e-6));
}

TEST_CASE ("A cut that would leave a piece too short for a pattern is not made", "[model][split]")
{
    // spec/midiimport.qnt, splitPieces: the piece's pattern would be held to
    // Pattern::minLengthBeats and its placement would grow past the next.
    Fixture f;
    auto pattern = f.synth.addPattern ("Ba1", 8.0, nullptr);
    pattern.addNote (0.0, 1.0, 60, 100, nullptr);
    ClipPlacement placement;
    placement.length = 4.02;   // just past a bar line
    auto clip = f.song.getPlaylist().addClip (f.synth, pattern, 0.0, placement, nullptr);

    CHECK_FALSE (patternsplit::wouldSplit (f.song, clip, { 4.0 }));
    CHECK_FALSE (patternsplit::splitClip (f.song, clip, { 4.0 }, &f.um).has_value());

    // With a usable cut beside it, that one is made and the short one is not.
    const auto result = patternsplit::splitClip (f.song, clip, { 2.0, 4.0 }, &f.um);
    REQUIRE (result.has_value());
    REQUIRE (result->clips.size() == 2);
    CHECK_THAT (result->clips[1].getStart() + 2.02, WithinAbs (4.02, 1.0e-9));
    CHECK_THAT (result->clips[1].getLength (f.synth.findPattern (result->clips[1].getPatternId())->getLengthBeats()),
                WithinAbs (2.02, 1.0e-9));
}
