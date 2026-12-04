// A visual sampler's model: what a pad stores, and when a hit is on screen.
// The Video window and the export both draw from these, so a hit counted at
// the wrong beat here is a picture at the wrong moment in the MP4.

#include <catch2/catch_test_macros.hpp>

#include "model/VisualSampler.h"

using namespace carve::model;

namespace
{
struct Fixture
{
    Song song = Song::create ("Video");
    juce::UndoManager um;
    Generator visual = song.addGenerator ("Visual", Generator::visualSamplerType, &um);
    Pattern pattern = visual.createPattern (&um, 4.0);

    // A pad on `note`, the way the Inst tab puts a picture on one.
    VisualPad addPad (int note, const juce::String& file)
    {
        auto sound = visual.addSound (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (file), &um);
        sound.setRootNote (note, &um);
        sound.setKeyRange (note, note, &um);
        return VisualPad (sound.state);
    }
};
} // namespace

TEST_CASE ("A visual sampler is a generator with pads but no sound", "[visual]")
{
    Fixture f;
    CHECK (f.visual.isVisualSampler());
    CHECK (f.visual.hasPads());
    CHECK (! f.visual.isDrumKit());
    CHECK (! f.visual.isSampler());
    CHECK (! f.visual.canReplaceInstrument());
}

TEST_CASE ("A pad stores only what differs from its defaults", "[visual]")
{
    Fixture f;
    auto pad = f.addPad (36, "a.png");
    const auto fresh = pad.state.getNumProperties();

    CHECK (pad.getEffect() == VisualPad::Effect::none);
    CHECK (pad.getAmount() == VisualPad::defaultAmount);
    CHECK (pad.getOpacity() == 1.0f);
    CHECK (! pad.isOneShot());
    CHECK (pad.getPlayMode() == VisualPad::PlayMode::loop);
    CHECK (pad.getRate() == VisualPad::Rate::eighth);

    pad.setEffect (VisualPad::Effect::wobble, &f.um);
    pad.setAmount (0.8f, &f.um);
    pad.setOpacity (0.25f, &f.um);
    pad.setOneShot (true, &f.um);
    pad.setPlayMode (VisualPad::PlayMode::pingpong, &f.um);
    pad.setRate (VisualPad::Rate::source, &f.um);

    // Read back through a fresh wrapper, from the tree alone.
    VisualPad again (pad.state);
    CHECK (again.getEffect() == VisualPad::Effect::wobble);
    CHECK (again.getAmount() == 0.8f);
    CHECK (again.getOpacity() == 0.25f);
    CHECK (again.isOneShot());
    CHECK (again.getPlayMode() == VisualPad::PlayMode::pingpong);
    CHECK (again.getRate() == VisualPad::Rate::source);

    // Back to the defaults: nothing left behind in the file.
    pad.setEffect (VisualPad::Effect::none, &f.um);
    pad.setAmount (VisualPad::defaultAmount, &f.um);
    pad.setOpacity (1.0f, &f.um);
    pad.setOneShot (false, &f.um);
    pad.setPlayMode (VisualPad::PlayMode::loop, &f.um);
    pad.setRate (VisualPad::Rate::eighth, &f.um);
    CHECK (pad.state.getNumProperties() == fresh);

    // The names the panel lists line up with the enums.
    CHECK (VisualPad::getEffectNames().size() == 8);
    CHECK (VisualPad::getPlayModeNames().size() == 3);
    CHECK (VisualPad::getRateNames().size() == 6);
}

TEST_CASE ("Song-mode hits repeat the pattern and stop at the clip's end", "[visual]")
{
    Fixture f;
    f.pattern.addNote (0.0, 1.0, 36, 100, &f.um);
    f.pattern.addNote (2.0, 1.0, 37, 90, &f.um);

    // Ten beats of a four-beat pattern from beat 8, up a semitone: two whole
    // repeats and half of a third, which still holds the note at its start.
    ClipPlacement placement;
    placement.length = 10.0;
    placement.transpose = 1;
    f.song.getPlaylist().addClip (f.visual, f.pattern, 8.0, placement, &f.um);

    const auto hits = getVisualHits (f.song, f.visual);
    REQUIRE (hits.size() == 5);
    CHECK (hits[0] == VisualHit { 37, 8.0, 9.0, 100 });
    CHECK (hits[1] == VisualHit { 38, 10.0, 11.0, 90 });
    CHECK (hits[2].startBeat == 12.0);
    CHECK (hits[3].startBeat == 14.0);
    CHECK (hits[4] == VisualHit { 37, 16.0, 17.0, 100 });
}

TEST_CASE ("Pattern-mode hits loop the auditioned pattern from zero", "[visual]")
{
    Fixture f;
    f.pattern.addNote (1.0, 0.5, 40, 100, &f.um);

    const auto hits = getVisualHits (f.pattern, 8.0);
    REQUIRE (hits.size() == 2);
    CHECK (hits[0].startBeat == 1.0);
    CHECK (hits[1].startBeat == 5.0);
    CHECK (hits[1].endBeat == 5.5);
}

TEST_CASE ("A gated pad shows while held, a one-shot until the next hit", "[visual]")
{
    Fixture f;
    auto gated = f.addPad (36, "a.png");
    auto oneShot = f.addPad (37, "b.png");
    oneShot.setOneShot (true, &f.um);
    const auto pads = getVisualPads (f.visual);
    REQUIRE (pads.size() == 2);

    const std::vector<VisualHit> hits { { 37, 0.0, 0.25, 100 },
                                        { 36, 2.0, 3.0, 100 },
                                        { 99, 2.5, 3.0, 100 },    // no pad there: never shown
                                        { 36, 4.0, 5.0, 100 } };

    auto notesAt = [&] (double beat)
    {
        std::vector<int> notes;
        for (const auto& hit : getShownVisualHits (hits, beat, pads))
            notes.push_back (hit.note);
        return notes;
    };

    CHECK (notesAt (0.1) == std::vector<int> { 37 });
    CHECK (notesAt (1.0) == std::vector<int> { 37 });       // past its note-off, still up
    CHECK (notesAt (2.5) == std::vector<int> { 36 });       // the next hit took it down
    CHECK (notesAt (3.5).empty());                          // a gated pad goes at note-off
    CHECK (notesAt (4.0) == std::vector<int> { 36 });
    CHECK (gated.getNote() == 36);
}

TEST_CASE ("A picture clip shows its pad for exactly its length", "[visual]")
{
    Fixture f;
    auto pad = f.addPad (36, "a.png");
    pad.setOneShot (true, &f.um);   // ignored by a placed clip
    f.addPad (37, "b.png");

    auto playlist = f.song.getPlaylist();
    playlist.addVisualClip (f.visual, 36, 1.0, 0.75, &f.um);
    playlist.addVisualClip (f.visual, 37, 4.0, 2.0, &f.um);

    const auto hits = getVisualHits (f.song, f.visual);
    REQUIRE (hits.size() == 2);
    CHECK (hits[0].placed);
    CHECK (hits[0].startBeat == 1.0);
    CHECK (hits[0].endBeat == 1.75);

    const auto pads = getVisualPads (f.visual);
    auto notesAt = [&] (double beat)
    {
        std::vector<int> notes;
        for (const auto& hit : getShownVisualHits (hits, beat, pads))
            notes.push_back (hit.note);
        return notes;
    };

    CHECK (notesAt (0.5).empty());
    CHECK (notesAt (1.5) == std::vector<int> { 36 });
    CHECK (notesAt (2.0).empty());                         // one-shot or not, the clip ends it
    CHECK (notesAt (5.9) == std::vector<int> { 37 });
    CHECK (f.song.getLengthBeats() >= 6.0);
}

TEST_CASE ("Picture clips go with their generator, and come with its duplicate", "[visual]")
{
    Fixture f;
    f.addPad (36, "a.png");
    auto playlist = f.song.getPlaylist();
    playlist.addVisualClip (f.visual, 36, 0.0, 1.0, &f.um);

    const auto copy = f.song.duplicateGenerator (f.visual, &f.um);
    CHECK (playlist.getVisualClips().size() == 2);

    f.song.removeGenerator (f.visual, &f.um);
    REQUIRE (playlist.getVisualClips().size() == 1);
    CHECK (playlist.getVisualClips()[0].getGeneratorId() == copy.getId());
}

TEST_CASE ("The pad painted with is the one picked, while it has a picture", "[visual]")
{
    Fixture f;
    CHECK (! getCurrentPadNote (f.visual));

    f.addPad (40, "a.png");
    f.addPad (38, "b.png");
    CHECK (getCurrentPadNote (f.visual) == 38);   // the first pad of the grid

    setCurrentPadNote (f.visual, 40);
    CHECK (getCurrentPadNote (f.visual) == 40);

    setCurrentPadNote (f.visual, 50);             // an empty pad
    CHECK (getCurrentPadNote (f.visual) == 38);
}
