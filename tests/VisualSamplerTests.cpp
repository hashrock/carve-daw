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
    CHECK (pad.getPlayMode() == VisualPad::PlayMode::loop);
    CHECK (pad.getRate() == VisualPad::Rate::eighth);

    pad.setEffect (VisualPad::Effect::wobble, &f.um);
    pad.setAmount (0.8f, &f.um);
    pad.setOpacity (0.25f, &f.um);
    pad.setPlayMode (VisualPad::PlayMode::pingpong, &f.um);
    pad.setRate (VisualPad::Rate::source, &f.um);

    // Read back through a fresh wrapper, from the tree alone.
    VisualPad again (pad.state);
    CHECK (again.getEffect() == VisualPad::Effect::wobble);
    CHECK (again.getAmount() == 0.8f);
    CHECK (again.getOpacity() == 0.25f);
    CHECK (again.getPlayMode() == VisualPad::PlayMode::pingpong);
    CHECK (again.getRate() == VisualPad::Rate::source);

    // Back to the defaults: nothing left behind in the file.
    pad.setEffect (VisualPad::Effect::none, &f.um);
    pad.setAmount (VisualPad::defaultAmount, &f.um);
    pad.setOpacity (1.0f, &f.um);
    pad.setPlayMode (VisualPad::PlayMode::loop, &f.um);
    pad.setRate (VisualPad::Rate::eighth, &f.um);
    CHECK (pad.state.getNumProperties() == fresh);

    // The names the panel lists line up with the enums.
    CHECK (VisualPad::getEffectNames().size() == 8);
    CHECK (VisualPad::getPlayModeNames().size() == 3);
    CHECK (VisualPad::getRateNames().size() == 6);
}

TEST_CASE ("A picture clip shows its pad for exactly its length", "[visual]")
{
    Fixture f;
    f.addPad (36, "a.png");
    f.addPad (37, "b.png");

    auto playlist = f.song.getPlaylist();
    playlist.addVisualClip (f.visual, 36, 1.0, 0.75, &f.um);
    playlist.addVisualClip (f.visual, 37, 4.0, 2.0, &f.um);

    const auto hits = getVisualHits (f.song, f.visual);
    REQUIRE (hits.size() == 2);
    CHECK (hits[0] == VisualHit { 36, 1.0, 1.75 });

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
    CHECK (notesAt (2.0).empty());                         // the clip's end takes it down
    CHECK (notesAt (5.9) == std::vector<int> { 37 });

    // A clip on a pad with no picture shows nothing.
    playlist.addVisualClip (f.visual, 50, 8.0, 1.0, &f.um);
    CHECK (notesAt (8.5).empty());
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
