// Packing a song with its files: the zip opens elsewhere with everything
// found, and carries no path from this machine.

#include <catch2/catch_test_macros.hpp>

#include "model/SongBundle.h"

using namespace carve::model;

namespace
{
struct TempFolder
{
    juce::File dir = juce::File::createTempFile ("carve-bundle");
    TempFolder()  { dir.createDirectory(); }
    ~TempFolder() { dir.deleteRecursively(); }

    juce::File make (const juce::String& path, const juce::String& text) const
    {
        auto f = dir.getChildFile (path);
        f.getParentDirectory().createDirectory();
        f.replaceWithText (text);
        return f;
    }
};
} // namespace

TEST_CASE ("A bundle holds each file once, under a name of its own", "[bundle]")
{
    TempFolder source;
    const auto kickA = source.make ("a/kick.wav", "A");
    const auto kickB = source.make ("b/kick.wav", "B");
    const auto picture = source.make ("pics/cut.gif", "G");
    const auto gone = source.dir.getChildFile ("gone/snare.wav");

    auto song = Song::create ("Mix");
    auto audio = song.addGenerator ("Audio", Generator::audioType, nullptr);
    auto video = song.addGenerator ("Video", Generator::visualSamplerType, nullptr);
    auto playlist = song.getPlaylist();
    playlist.addAudioClip (audio, kickA, 0.0, 1.0, nullptr);
    playlist.addAudioClip (audio, kickA, 4.0, 1.0, nullptr);   // the same file again
    playlist.addAudioClip (audio, kickB, 8.0, 1.0, nullptr);   // another file, same name
    playlist.addAudioClip (audio, gone, 12.0, 1.0, nullptr);
    playlist.addVisualClip (video, picture, 0.0, 4.0, nullptr);

    const auto bundle = planSongBundle (song);

    REQUIRE (bundle.files.size() == 3);
    CHECK (bundle.missing == juce::StringArray { "snare.wav" });

    juce::StringArray paths;
    for (const auto& entry : bundle.files)
        paths.add (entry.pathInBundle);
    CHECK (paths.contains ("Media/kick.wav"));
    CHECK (paths.contains ("Media/kick 2.wav"));
    CHECK (paths.contains ("Media/cut.gif"));

    // Nothing of this machine's folders in the song that goes with it, and
    // the song being exported is left as it was.
    CHECK (! bundle.songXml.contains (source.dir.getFullPathName()));
    CHECK (playlist.getAudioClips()[0].state[ids::file].toString() == kickA.getFullPathName());

    // Unzipped somewhere else, it opens with everything found.
    TempFolder out;
    const auto zipFile = out.dir.getChildFile ("Mix.zip");
    {
        juce::FileOutputStream stream (zipFile);
        REQUIRE (writeSongBundle (bundle, "Mix", stream));
    }

    juce::ZipFile zip (zipFile);
    REQUIRE (zip.uncompressTo (out.dir).wasOk());

    const auto loaded = Song::loadFromFile (out.dir.getChildFile ("Mix/Mix.carve"));
    REQUIRE (loaded);

    const auto clips = loaded->getPlaylist().getAudioClips();
    REQUIRE (clips.size() == 4);
    CHECK (clips[0].getFile().loadFileAsString() == "A");
    CHECK (clips[1].getFile() == clips[0].getFile());
    CHECK (clips[2].getFile().loadFileAsString() == "B");
    CHECK (loaded->getPlaylist().getVisualClips()[0].getFile().loadFileAsString() == "G");

    // The one that was missing is still missing, and asks for Media/snare.wav.
    REQUIRE (loaded->findMissingMedia().size() == 1);
    CHECK (FileRef::getFileName (loaded->findMissingMedia()[0]) == "snare.wav");
}

TEST_CASE ("A voicebank goes into a bundle folder and all", "[bundle]")
{
    TempFolder source;
    source.make ("Teto/oto.ini", "oto");
    source.make ("Teto/a/_a.wav", "a");

    auto song = Song::create ("Sing");
    auto singer = song.addGenerator ("Teto", Generator::utauType, nullptr);
    singer.addSound (source.dir.getChildFile ("Teto"), nullptr);

    const auto bundle = planSongBundle (song);

    juce::StringArray paths;
    for (const auto& entry : bundle.files)
        paths.add (entry.pathInBundle);
    paths.sort (false);

    CHECK (paths == juce::StringArray { "Media/Teto/a/_a.wav", "Media/Teto/oto.ini" });
    CHECK (bundle.missing.isEmpty());
}
