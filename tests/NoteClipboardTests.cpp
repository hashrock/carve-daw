// The piano roll's clipboard: notes copied in one pattern's editor and pasted
// into another -- including a pattern of a different generator, which is how
// a phrase moves between tracks -- and where a paste lands for the pointer or the
// playhead.
//
// What is under test is src/app/NoteClipboard.h, which PianoRollComponent
// calls for its Cmd+C / Cmd+V and for the touch build's copy pad and paste
// button: the component only turns the pointer or the playhead into a beat.

#include <cmath>

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include "app/NoteClipboard.h"
#include "model/SongModel.h"

using namespace carve::model;
namespace clip = carve::app::noteclipboard;

namespace
{
constexpr double tolerance = 1.0e-9;

// The roll's own: C1 to C7, a 1/32 shortest note.
const clip::Limits rollLimits { 24, 96, 1.0 / 32.0, 100 };

struct TwoGenerators
{
    Song song = Song::create ("Clipboard");
    juce::UndoManager um;
    Generator lead = song.addGenerator ("Lead", Generator::synthType, &um);
    Generator bass = song.addGenerator ("Bass", Generator::synthType, &um);
    Pattern phrase = lead.createPattern (&um, 8.0);
    Pattern target = bass.createPattern (&um, 8.0);

    TwoGenerators()
    {
        auto first = phrase.addNote (2.0, 1.0, 60, 90, &um);
        first.setLyric ("la", &um);
        phrase.addNote (2.5, 0.5, 64, 110, &um);
        phrase.addNote (3.0, 2.0, 67, 70, &um);
        phrase.addNote (6.0, 1.0, 72, 100, &um);   // not copied
    }

    // The first three notes, as a selection would hold them.
    std::vector<juce::ValueTree> selection() const
    {
        return { phrase.getNote (0).state, phrase.getNote (1).state, phrase.getNote (2).state };
    }
};

const Note* noteAt (const std::vector<Note>& notes, double start, int pitch)
{
    for (const auto& note : notes)
        if (std::abs (note.getStart() - start) < tolerance && note.getPitch() == pitch)
            return &note;

    return nullptr;
}
} // namespace

TEST_CASE ("Copied notes read back as they were copied", "[clipboard][notes]")
{
    TwoGenerators f;
    const auto payload = clip::decode (clip::encode (f.selection()), rollLimits);

    REQUIRE (payload.has_value());
    CHECK (std::abs (payload->origin - 2.0) < tolerance);   // the block's start, not the pattern's
    REQUIRE (payload->notes.size() == 3);

    CHECK (payload->notes[0].start == 2.0);
    CHECK (payload->notes[0].length == 1.0);
    CHECK (payload->notes[0].pitch == 60);
    CHECK (payload->notes[0].velocity == 90);
    CHECK (payload->notes[0].extras[ids::lyric].toString() == "la");
    CHECK (payload->notes[1].velocity == 110);
}

TEST_CASE ("Only our own payload reads as notes", "[clipboard][notes]")
{
    CHECK_FALSE (clip::decode ("", rollLimits));
    CHECK_FALSE (clip::decode ("some lyrics", rollLimits));
    CHECK_FALSE (clip::decode ("<CARVECLIPS version=\"1\"><CLIP start=\"0\"/></CARVECLIPS>", rollLimits));
    CHECK_FALSE (clip::decode ("<CARVENOTES origin=\"0\"/>", rollLimits));   // no notes in it
    CHECK (clip::encode ({}).isEmpty());

    // Someone else's numbers are made sense of, not trusted.
    const auto odd = clip::decode ("<CARVENOTES><NOTE start=\"-3\" length=\"0\" pitch=\"200\" velocity=\"900\"/></CARVENOTES>",
                                   rollLimits);
    REQUIRE (odd.has_value());
    CHECK (odd->notes[0].start == 0.0);
    CHECK (odd->notes[0].length == rollLimits.minLengthBeats);
    CHECK (odd->notes[0].pitch == rollLimits.highestPitch);
    CHECK (odd->notes[0].velocity == Note::clampVelocity (900));
}

TEST_CASE ("A paste lands on the grid line at or before the pointer or the playhead", "[clipboard][notes]")
{
    // A sixteenth grid.
    CHECK (clip::targetBeatAt (3.0, 0.25) == 3.0);       // on a line: that line
    CHECK (clip::targetBeatAt (3.24, 0.25) == 3.0);      // just short of the next: still this one
    CHECK (clip::targetBeatAt (3.26, 0.25) == 3.25);
    CHECK (clip::targetBeatAt (-0.4, 0.25) == 0.0);      // left of the pattern: its start

    // A triplet grid's lines fall on thirds, and a beat a hair past one counts
    // as on it rather than a whole division back.
    CHECK (std::abs (clip::targetBeatAt (2.0 / 3.0, 1.0 / 3.0) - 2.0 / 3.0) < tolerance);
    CHECK (std::abs (clip::targetBeatAt (0.9, 1.0 / 3.0) - 2.0 / 3.0) < tolerance);

    // Snap off: exactly where the finger is.
    CHECK (clip::targetBeatAt (3.1234, 0.0) == 3.1234);
}

TEST_CASE ("The paste target is always a grid line at most one division back", "[clipboard][notes]")
{
    // Its result checked: a bare rc::check() reports a counterexample and
    // returns false, but fails no test.
    const auto ok = rc::check ("The paste target is always a grid line at most one division back", []
    {
        const auto gridSteps = *rc::gen::inRange (1, 13);
        const auto grid = 1.0 / gridSteps;
        const auto beat = *rc::gen::inRange (0, 64 * 96) / 96.0;
        const auto target = clip::targetBeatAt (beat, grid);

        RC_ASSERT (target <= beat + tolerance);
        RC_ASSERT (beat - target < grid + tolerance);
        RC_ASSERT (std::abs (std::remainder (target, grid)) < 1.0e-6);
    });

    REQUIRE (ok);
}

TEST_CASE ("Notes copied from one generator paste into another's pattern", "[clipboard][notes]")
{
    TwoGenerators f;
    const auto payload = clip::decode (clip::encode (f.selection()), rollLimits);
    REQUIRE (payload.has_value());

    // Aimed at beat 4.3 with a quarter-beat grid: the block starts on 4.25,
    // and every note keeps its place in it and its pitch.
    f.um.beginNewTransaction();
    const auto pasted = clip::pasteInto (f.target, *payload, clip::targetBeatAt (4.3, 0.25), &f.um);

    REQUIRE (pasted.size() == 3);
    const auto notes = f.target.getNotes();
    REQUIRE (notes.size() == 3);

    const auto* first = noteAt (notes, 4.25, 60);
    REQUIRE (first != nullptr);
    CHECK (first->getLength() == 1.0);
    CHECK (first->getVelocity() == 90);
    CHECK (first->getLyric() == "la");   // the extras travel with the note
    CHECK (noteAt (notes, 4.75, 64) != nullptr);
    CHECK (noteAt (notes, 5.25, 67) != nullptr);

    // The pasted trees are the target's own, not the source's.
    for (const auto& state : pasted)
        CHECK (state.getParent() == f.target.state);

    // The source is untouched, and the paste is one step of undo.
    CHECK (f.phrase.getNumNotes() == 4);
    f.um.undo();
    CHECK (f.target.getNumNotes() == 0);
}

TEST_CASE ("A paste keeps the block's shape against the end of the pattern", "[clipboard][notes]")
{
    TwoGenerators f;
    const auto payload = clip::decode (clip::encode (f.selection()), rollLimits);
    REQUIRE (payload.has_value());

    // The block is three beats long (2..5); aimed at 7 in an 8-beat
    // pattern it moves back as a whole until it fits, rather than having its
    // last note squashed or left hanging past the end.
    CHECK (std::abs (clip::offsetFor (*payload, 7.0, 8.0) - 3.0) < tolerance);

    clip::pasteInto (f.target, *payload, 7.0, &f.um);
    CHECK (noteAt (f.target.getNotes(), 5.0, 60) != nullptr);
    CHECK (noteAt (f.target.getNotes(), 6.0, 67) != nullptr);

    // With no target -- the pointer was off the grid -- the notes go back
    // exactly where they were copied from.
    CHECK (clip::offsetFor (*payload, std::nullopt, 8.0) == 0.0);
}
