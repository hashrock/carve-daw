// The song-wide passes over the playlist that have to reach every kind of
// placement -- pattern clips, audio clips and picture clips alike -- and the
// walk over every node that names a file. Each case puts all three kinds in
// the song, so a pass that forgets one of them fails here rather than in a
// song that happens to use it.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "model/SongBundle.h"

using namespace carve::model;
using Catch::Matchers::WithinAbs;

namespace
{
// One generator of each family, each with a placement on the playlist.
struct Fixture
{
    Song song = Song::create ("Kinds");
    juce::UndoManager um;
    Generator synth = song.addGenerator ("Synth", Generator::synthType, &um);
    Generator audio = song.addGenerator ("Audio", Generator::audioType, &um);
    Generator visual = song.addGenerator ("Visual", Generator::visualSamplerType, &um);
    Pattern pattern = synth.createPattern (&um, 8.0);

    Fixture()
    {
        song.setTempo (120.0, nullptr);
        auto playlist = song.getPlaylist();
        playlist.addClip (synth, pattern, 4.0, &um);
        auto clip = playlist.addAudioClip (audio, juce::File ("/nowhere/take.wav"), 8.0, 3.0, &um);
        clip.setOffsetSeconds (0.5, &um);
        playlist.addVisualClip (visual, juce::File ("/nowhere/cut.png"), 0.0, 10.0, &um);
    }

    int count (const juce::String& generatorId) const
    {
        int n = 0;
        for (const auto& child : song.getPlaylist().state)
            if (child[ids::generatorId].toString() == generatorId)
                ++n;
        return n;
    }
};

struct TempFolder
{
    juce::File dir = juce::File::createTempFile ("carve-kinds");
    TempFolder()  { dir.createDirectory(); }
    ~TempFolder() { dir.deleteRecursively(); }

    juce::File make (const juce::String& path) const
    {
        auto f = dir.getChildFile (path);
        f.getParentDirectory().createDirectory();
        f.replaceWithText (path);
        return f;
    }
};
} // namespace

TEST_CASE ("Loading gives every kind of placement an id", "[playlist]")
{
    const auto song = Song::fromXml (R"(<SONG name="x"><GENERATORS/><PLAYLIST>
        <CLIP generatorId="g" patternId="p" start="0"/>
        <AUDIOCLIP generatorId="a" file="/nowhere/a.wav" start="0" length="1"/>
        <VISUALCLIP generatorId="v" file="/nowhere/v.png" start="0" length="1"/>
        </PLAYLIST></SONG>)");
    REQUIRE (song);

    const auto playlist = song->getPlaylist().state;
    REQUIRE (playlist.getNumChildren() == 3);

    for (const auto& child : playlist)
        CHECK (child[ids::id].toString().isNotEmpty());
}

TEST_CASE ("Loading clamps every kind of placement into range", "[playlist]")
{
    const auto song = Song::fromXml (R"(<SONG name="x"><GENERATORS/><PLAYLIST>
        <CLIP id="c" generatorId="g" patternId="p" start="-4" length="0.001"/>
        <AUDIOCLIP id="a" generatorId="a" file="/nowhere/a.wav" start="-2" length="0.01" offset="-1"/>
        <VISUALCLIP id="v" generatorId="v" file="/nowhere/v.png" start="-1" length="0.001"/>
        </PLAYLIST></SONG>)");
    REQUIRE (song);

    const auto playlist = song->getPlaylist().state;
    const auto clip = playlist.getChildWithName (ids::CLIP);
    const auto audio = playlist.getChildWithName (ids::AUDIOCLIP);
    const auto visual = playlist.getChildWithName (ids::VISUALCLIP);

    CHECK ((double) clip[ids::start] == 0.0);
    CHECK ((double) clip[ids::length] == PlaylistClip::minLengthBeats);
    CHECK ((double) audio[ids::start] == 0.0);
    CHECK ((double) audio[ids::length] == AudioClip::minLengthSeconds);
    CHECK ((double) audio[ids::offset] == 0.0);
    CHECK ((double) visual[ids::start] == 0.0);
    CHECK ((double) visual[ids::length] == VisualClip::minLengthBeats);
}

TEST_CASE ("A song is as long as the last placement of any kind", "[playlist]")
{
    Fixture f;

    // The picture ends at 10, the pattern clip at 4 + 8 = 12, and the audio
    // clip three seconds -- six beats at 120 -- after beat 8.
    CHECK_THAT (f.song.getLengthBeats(), WithinAbs (14.0, 1e-9));

    f.song.removeGenerator (f.audio, &f.um);
    CHECK_THAT (f.song.getLengthBeats(), WithinAbs (12.0, 1e-9));

    f.song.removeGenerator (f.synth, &f.um);
    CHECK_THAT (f.song.getLengthBeats(), WithinAbs (10.0, 1e-9));

    // A pattern clip whose pattern has gone counts for nothing.
    auto other = f.song.addGenerator ("Other", Generator::synthType, &f.um);
    auto gone = other.createPattern (&f.um, 64.0);
    f.song.getPlaylist().addClip (other, gone, 32.0, &f.um);
    other.removePattern (gone, &f.um);
    CHECK_THAT (f.song.getLengthBeats(), WithinAbs (10.0, 1e-9));
}

TEST_CASE ("Removing a generator takes its placements of every kind, and only those", "[playlist]")
{
    Fixture f;

    for (auto* generator : { &f.synth, &f.audio, &f.visual })
    {
        const auto id = generator->getId();
        const auto total = f.song.getPlaylist().state.getNumChildren();
        REQUIRE (f.count (id) == 1);

        f.um.beginNewTransaction();
        f.song.removeGenerator (*generator, &f.um);
        CHECK (f.count (id) == 0);
        CHECK (f.song.getPlaylist().state.getNumChildren() == total - 1);
    }

    // One undo per removal brings each back.
    for (int i = 0; i < 3; ++i)
        f.um.undo();

    CHECK (f.song.getGenerators().size() == 3);

    CHECK (f.song.getPlaylist().state.getNumChildren() == 3);
}

TEST_CASE ("Duplicating a generator copies its placements of every kind", "[playlist]")
{
    Fixture f;
    auto playlist = f.song.getPlaylist();
    playlist.getAudioClips()[0].state.setProperty (ids::relPath, "take.wav", nullptr);

    for (auto* generator : { &f.synth, &f.audio, &f.visual })
    {
        const auto copy = f.song.duplicateGenerator (*generator, &f.um);
        REQUIRE (f.count (copy.getId()) == 1);
        CHECK (f.count (generator->getId()) == 1);
    }

    REQUIRE (playlist.getClips().size() == 2);
    REQUIRE (playlist.getAudioClips().size() == 2);
    REQUIRE (playlist.getVisualClips().size() == 2);

    // A pattern clip plays the copy's own pattern...
    const auto patternCopy = playlist.getClips()[1];
    CHECK (patternCopy.getPatternId() != f.pattern.getId());
    CHECK (patternCopy.getStart() == 4.0);

    // ...and a file placement is the same node with a new id and row:
    // everything else, the relative path included, comes along as it was.
    const auto audioSource = playlist.getAudioClips()[0];
    const auto audioCopy = playlist.getAudioClips()[1];
    CHECK (audioCopy.getId() != audioSource.getId());
    CHECK (audioCopy.getGeneratorId() != audioSource.getGeneratorId());
    CHECK (audioCopy.getStart() == 8.0);
    CHECK (audioCopy.getLengthSeconds() == 3.0);
    CHECK (audioCopy.getOffsetSeconds() == 0.5);
    CHECK (audioCopy.state[ids::relPath].toString() == "take.wav");

    const auto visualCopy = playlist.getVisualClips()[1];
    CHECK (visualCopy.getId() != playlist.getVisualClips()[0].getId());
    CHECK (visualCopy.getLength() == 10.0);
}

TEST_CASE ("Media is walked sounds first, then audio clips, then pictures", "[playlist]")
{
    TempFolder folder;
    auto song = Song::create ("Order");
    auto sampler = song.addGenerator ("Sampler", Generator::samplerType, nullptr);
    auto audio = song.addGenerator ("Audio", Generator::audioType, nullptr);
    auto visual = song.addGenerator ("Visual", Generator::visualSamplerType, nullptr);
    auto playlist = song.getPlaylist();

    // In the document the picture comes before the audio clip; the walk
    // does not follow the document.
    playlist.addVisualClip (visual, folder.dir.getChildFile ("gone/picture.gif"), 0.0, 1.0, nullptr);
    playlist.addAudioClip (audio, folder.dir.getChildFile ("gone/take.wav"), 0.0, 1.0, nullptr);
    sampler.addSound (folder.dir.getChildFile ("gone/hit.wav"), nullptr);

    const auto missing = song.findMissingMedia();
    REQUIRE (missing.size() == 3);
    CHECK (FileRef::getFileName (missing[0]) == "hit.wav");
    CHECK (FileRef::getFileName (missing[1]) == "take.wav");
    CHECK (FileRef::getFileName (missing[2]) == "picture.gif");

    // The same order decides which of two same-named files keeps its name
    // in a bundle.
    auto named = Song::create ("Names");
    auto audio2 = named.addGenerator ("Audio", Generator::audioType, nullptr);
    auto visual2 = named.addGenerator ("Visual", Generator::visualSamplerType, nullptr);
    named.getPlaylist().addVisualClip (visual2, folder.make ("pics/cut.gif"), 0.0, 1.0, nullptr);
    named.getPlaylist().addAudioClip (audio2, folder.make ("sounds/cut.gif"), 0.0, 1.0, nullptr);

    const auto bundle = planSongBundle (named);
    REQUIRE (bundle.files.size() == 2);
    CHECK (bundle.files[0].source == folder.dir.getChildFile ("sounds/cut.gif"));
    CHECK (bundle.files[0].pathInBundle == "Media/cut.gif");
    CHECK (bundle.files[1].pathInBundle == "Media/cut 2.gif");
}

TEST_CASE ("hasPatternNotes: patterns made but not placed are told apart from nothing made", "[song][playlist]")
{
    auto song = Song::create ("Unplaced");
    juce::UndoManager um;
    CHECK_FALSE (song.hasPatternNotes());

    auto synth = song.addGenerator ("Synth", Generator::synthType, &um);
    auto pattern = synth.createPattern (&um, 4.0);
    CHECK_FALSE (song.hasPatternNotes());   // a pattern, but an empty one

    um.beginNewTransaction();
    pattern.addNote (0.0, 1.0, 60, 100, &um);
    CHECK (song.hasPatternNotes());
    CHECK (song.getLengthBeats() == 0.0);   // still nothing for Song mode to play

    um.undo();
    CHECK_FALSE (song.hasPatternNotes());
}

TEST_CASE ("A song keeps the play mode it was left in", "[model][playmode]")
{
    auto song = Song::create ("Mode");
    CHECK_FALSE (song.getSavedPatternMode().has_value());   // the app decides

    const auto before = song.state.createCopy();
    juce::UndoManager um;
    um.beginNewTransaction();
    song.setSavedPatternMode (false);

    // Saved, and so something to save, but nothing to undo.
    CHECK_FALSE (isSameDocument (before, song.state));
    CHECK_FALSE (um.canUndo());

    const auto reloaded = Song::fromXml (song.toXmlString());
    REQUIRE (reloaded.has_value());
    CHECK (reloaded->getSavedPatternMode() == std::optional<bool> (false));

    song.setSavedPatternMode (true);
    CHECK (Song::fromXml (song.toXmlString())->getSavedPatternMode() == std::optional<bool> (true));

    // A value this build does not know reads as never set.
    song.state.setProperty (ids::transportMode, "arrangement", nullptr);
    CHECK_FALSE (song.getSavedPatternMode().has_value());
}
