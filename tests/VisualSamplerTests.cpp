// A video track's model: what a picture clip stores, and when it is on
// screen. The Video window and the export both draw from these, so a clip
// counted at the wrong beat here is a picture at the wrong moment in the MP4.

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

    static juce::File picture (const juce::String& name)
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile (name);
    }

    VisualClip place (const juce::String& name, double start, double length)
    {
        return song.getPlaylist().addVisualClip (visual, picture (name), start, length, &um);
    }
};

std::vector<juce::String> namesShownAt (const std::vector<VisualHit>& hits, double beat)
{
    std::vector<juce::String> names;

    for (const auto& hit : getShownVisualHits (hits, beat))
        names.push_back (hit.look.getFile().getFileName());

    return names;
}
} // namespace

TEST_CASE ("A video track is a generator with no sound, pads or patterns", "[visual]")
{
    Fixture f;
    CHECK (f.visual.isVisualSampler());
    CHECK (! f.visual.hasPads());
    CHECK (! f.visual.playsPatterns());
    CHECK (! f.visual.makesSound());
    CHECK (! f.visual.canReplaceInstrument());
}

TEST_CASE ("A picture clip names its file and stores only the look that differs", "[visual]")
{
    Fixture f;
    auto clip = f.place ("a.png", 0.0, 1.0);
    CHECK (clip.getFile() == Fixture::picture ("a.png"));
    CHECK (clip.getName() == "a");

    VisualLook look (clip.state);
    const auto fresh = clip.state.getNumProperties();

    CHECK (look.getEffect() == VisualLook::Effect::none);
    CHECK (look.getAmount() == VisualLook::defaultAmount);
    CHECK (look.getOpacity() == 1.0f);
    CHECK (look.getPlayMode() == VisualLook::PlayMode::loop);
    CHECK (look.getRate() == VisualLook::Rate::eighth);
    CHECK (look.getInterval() == VisualLook::Interval::quarter);

    look.setEffect (VisualLook::Effect::wobble, &f.um);
    look.setAmount (0.8f, &f.um);
    look.setOpacity (0.25f, &f.um);
    look.setPlayMode (VisualLook::PlayMode::pingpong, &f.um);
    look.setRate (VisualLook::Rate::source, &f.um);
    look.setInterval (VisualLook::Interval::bar, &f.um);

    // Read back through a fresh wrapper, from the tree alone.
    VisualLook again (clip.state);
    CHECK (again.getEffect() == VisualLook::Effect::wobble);
    CHECK (again.getAmount() == 0.8f);
    CHECK (again.getOpacity() == 0.25f);
    CHECK (again.getPlayMode() == VisualLook::PlayMode::pingpong);
    CHECK (again.getRate() == VisualLook::Rate::source);
    CHECK (again.getInterval() == VisualLook::Interval::bar);

    // A strobe's own is finer, and is what is not stored of it.
    again.setEffect (VisualLook::Effect::strobe, &f.um);
    CHECK (again.getInterval() == VisualLook::Interval::bar);
    again.setInterval (VisualLook::Interval::eighth, &f.um);
    CHECK (! clip.state.hasProperty (ids::visualInterval));
    CHECK (again.getInterval() == VisualLook::Interval::eighth);

    // Back to the defaults: nothing left behind in the file.
    look.setEffect (VisualLook::Effect::none, &f.um);
    look.setAmount (VisualLook::defaultAmount, &f.um);
    look.setOpacity (1.0f, &f.um);
    look.setPlayMode (VisualLook::PlayMode::loop, &f.um);
    look.setRate (VisualLook::Rate::eighth, &f.um);
    CHECK (clip.state.getNumProperties() == fresh);

    // The names the panel lists line up with the enums.
    CHECK (VisualLook::getEffectNames().size() == 8);
    CHECK (VisualLook::getIntervalNames().size() == 4);
    CHECK (VisualLook::getPlayModeNames().size() == 3);
    CHECK (VisualLook::getRateNames().size() == 6);
}

TEST_CASE ("A picture clip is on screen for exactly its length", "[visual]")
{
    Fixture f;
    f.place ("b.png", 4.0, 2.0);
    f.place ("a.png", 1.0, 0.75);

    const auto hits = getVisualHits (f.song, f.visual);
    REQUIRE (hits.size() == 2);
    CHECK (hits[0].startBeat == 1.0);   // in time order, whatever the order placed
    CHECK (hits[0].endBeat == 1.75);

    CHECK (namesShownAt (hits, 0.5).empty());
    CHECK (namesShownAt (hits, 1.5) == std::vector<juce::String> { "a.png" });
    CHECK (namesShownAt (hits, 1.75).empty());   // the clip's end takes it down
    CHECK (namesShownAt (hits, 5.9) == std::vector<juce::String> { "b.png" });
    CHECK (f.song.getLengthBeats() >= 6.0);
}

TEST_CASE ("Each picture clip keeps its own look", "[visual]")
{
    Fixture f;
    auto plain = f.place ("a.png", 0.0, 1.0);
    auto shaken = f.place ("a.png", 1.0, 1.0);
    VisualLook (shaken.state).setEffect (VisualLook::Effect::shake, &f.um);

    const auto hits = getVisualHits (f.song, f.visual);
    REQUIRE (hits.size() == 2);
    CHECK (hits[0].look.getEffect() == VisualLook::Effect::none);
    CHECK (hits[1].look.getEffect() == VisualLook::Effect::shake);
    CHECK (VisualLook (plain.state).getEffect() == VisualLook::Effect::none);
}

TEST_CASE ("Picture clips go with their generator, and come with its duplicate", "[visual]")
{
    Fixture f;
    auto playlist = f.song.getPlaylist();
    f.place ("a.png", 0.0, 1.0);

    const auto copy = f.song.duplicateGenerator (f.visual, &f.um);
    CHECK (playlist.getVisualClips().size() == 2);

    f.song.removeGenerator (f.visual, &f.um);
    REQUIRE (playlist.getVisualClips().size() == 1);
    CHECK (playlist.getVisualClips()[0].getGeneratorId() == copy.getId());
    CHECK (playlist.getVisualClips()[0].getFile() == Fixture::picture ("a.png"));
}

TEST_CASE ("A picture clip's file is media: missing when gone, found again beside the song", "[visual]")
{
    const auto folder = juce::File::createTempFile ("carve-visual");
    REQUIRE (folder.createDirectory());

    const auto songFile = folder.getChildFile ("song.carve");
    const auto picture = folder.getChildFile ("pics").getChildFile ("cut.png");
    REQUIRE (picture.create());

    auto song = Song::create ("Video");
    auto visual = song.addGenerator ("Visual", Generator::visualSamplerType, nullptr);
    auto clip = song.getPlaylist().addVisualClip (visual, picture, 0.0, 1.0, nullptr);
    CHECK (song.findMissingMedia().empty());

    // Saved, its path relative to the song is kept too...
    song.refreshMediaPaths (songFile);
    CHECK (clip.state[ids::relPath].toString().isNotEmpty());

    // ...so a song moved with its pictures finds them again.
    const auto moved = juce::File::createTempFile ("carve-visual-moved");
    REQUIRE (folder.moveFileTo (moved));
    CHECK (song.findMissingMedia().size() == 1);

    song.resolveMediaPaths (moved.getChildFile ("song.carve"));
    CHECK (clip.getFile() == moved.getChildFile ("pics").getChildFile ("cut.png"));
    CHECK (song.findMissingMedia().empty());

    moved.deleteRecursively();
}

TEST_CASE ("A picture loaded from the browser goes on the bar at the playhead", "[visual]")
{
    Fixture f;   // 4/4: a bar is four beats

    auto slot = findPictureSlot (f.song, f.visual, 5.5);
    CHECK (slot.startBeat == 4.0);
    CHECK (slot.lengthBeats == 4.0);

    // Before the song starts is its first bar.
    CHECK (findPictureSlot (f.song, f.visual, -3.0).startBeat == 0.0);
}

TEST_CASE ("A picture loaded from the browser never covers one already there", "[visual]")
{
    Fixture f;
    f.place ("a.png", 4.0, 4.0);
    f.place ("b.png", 9.0, 1.0);   // a beat into the bar after

    // The playhead's bar and the next are taken, the second only in part.
    CHECK (findPictureSlot (f.song, f.visual, 5.0).startBeat == 12.0);

    // A clip that ends where the bar starts leaves it free.
    CHECK (findPictureSlot (f.song, f.visual, 0.0).startBeat == 0.0);

    // Another track's pictures are no obstacle.
    auto other = f.song.addGenerator ("Other", Generator::visualSamplerType, &f.um);
    CHECK (findPictureSlot (f.song, other, 5.0).startBeat == 4.0);
}
