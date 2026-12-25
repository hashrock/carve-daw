// The first steps of a song, where people new to the app stopped: a new
// instrument with nothing on the playlist to open, lyrics poured over a
// melody just drawn, and a singer with no voicebank.

#include <catch2/catch_test_macros.hpp>

#include "app/GeneratorController.h"
#include "app/PianoRollComponent.h"
#include "app/TransientMessage.h"
#include "app/VoicelessSingers.h"

using namespace carve;
using G = model::Generator;

namespace
{
struct Setup
{
    model::Song song = model::Song::create ("First");
    juce::UndoManager undo;
    app::GeneratorController controller { song, undo };
    juce::File folder = juce::File::createTempFile ("carve-first");

    Setup()   { folder.createDirectory(); }
    ~Setup()  { folder.deleteRecursively(); }

    // An instrument made as the menus make one.
    void addInstrument()
    {
        const auto sfz = folder.getChildFile ("Piano.sfz");
        sfz.replaceWithText ("<region> sample=*sine\n");
        controller.addFromLibrary (app::MediaKind::sfz, sfz);
    }

    G addSinger (const char* name)
    {
        auto singer = song.addGenerator (name, G::utauType, nullptr);
        singer.createPattern (nullptr, 4.0);
        return singer;
    }
};
}

TEST_CASE ("A new instrument's empty pattern is at bar 1 while the playlist is on show", "[first-song]")
{
    Setup s;
    bool playlistShown = true;
    s.controller.placesFirstPattern = [&playlistShown] { return playlistShown; };

    s.addInstrument();
    REQUIRE (s.song.getNumGenerators() == 1);

    const auto clips = s.song.getPlaylist().getClips();
    REQUIRE (clips.size() == 1);
    CHECK (clips[0].getStart() == 0.0);
    CHECK (clips[0].getPatternId() == s.controller.getSelectedPatternId());
    CHECK (s.song.getLengthBeats() == 4.0);

    // One step with the instrument itself.
    s.undo.undo();
    CHECK (s.song.getNumGenerators() == 0);
    CHECK (s.song.getPlaylist().getClips().empty());

    // In Pattern mode it would be a clip nobody saw being put there.
    playlistShown = false;
    s.addInstrument();
    CHECK (s.song.getNumGenerators() == 1);
    CHECK (s.song.getPlaylist().getClips().empty());
}

TEST_CASE ("Lyrics typed over a melody just drawn go to all of it", "[first-song]")
{
    Setup s;
    auto pattern = s.addSinger ("Vocal").getPattern (0);
    std::vector<model::Note> notes;

    for (int i = 0; i < 4; ++i)
        notes.push_back (pattern.addNote (i, 1.0, 60 + i, 100, nullptr));

    app::PianoRollComponent roll (s.undo);
    roll.setPattern (pattern);
    CHECK (roll.getLyricTargets().size() == 4);

    // Drawing leaves the last note selected.
    roll.selectOnly (notes[3]);
    CHECK (roll.getLyricTargets().size() == 4);

    // Any other is a place to start from, and several are the ones meant.
    roll.selectOnly (notes[1]);
    REQUIRE (roll.getLyricTargets().size() == 3);
    CHECK (roll.getLyricTargets().front() == notes[1].state);

    roll.selectNotes ({ notes[2].state, notes[3].state });
    CHECK (roll.getLyricTargets().size() == 2);

    roll.selectOnly (notes[3]);
    roll.applyLyrics (roll.getLyricTargets(), { "sa", "ku", "ra" });
    CHECK (notes[0].getLyric() == "sa");
    CHECK (notes[2].getLyric() == "ra");
    CHECK (notes[3].getLyric().isEmpty());
}

TEST_CASE ("A singer with no voicebank is what the library is opened for", "[first-song]")
{
    Setup s;
    auto singer = s.addSinger ("UTAU Singer 1");
    s.controller.setSong (s.song);
    CHECK (s.controller.describeMissingVoice().isEmpty());

    int opened = 0;
    s.controller.onOpenVoiceLibrary = [&opened] { ++opened; };
    s.controller.getVoiceForSelected();
    CHECK (opened == 1);
    CHECK (s.controller.describeMissingVoice().isNotEmpty());

    // The voicebank used there goes to it, and not to a new singer.
    const auto bank = s.folder.getChildFile ("Bank");
    bank.createDirectory();
    bank.getChildFile ("oto.ini").replaceWithText ("a.wav=a,0,0,0,0,0\n");
    s.controller.addFromLibrary (app::MediaKind::voicebank, bank);
    CHECK (s.song.getNumGenerators() == 1);
    CHECK (singer.getVoicebankFolder() == bank);
    CHECK (s.controller.describeMissingVoice().isEmpty());
}

TEST_CASE ("Using a voicebank from the library says who sings with it", "[first-song]")
{
    Setup s;
    s.addSinger ("Main");
    s.controller.setSong (s.song);

    juce::String voice;
    juce::StringArray singers;
    int used = 0;
    s.controller.onVoiceUsed = [&] (const juce::String& voicebank, const juce::StringArray& names) { ++used; voice = voicebank; singers = names; };

    const auto bank = s.folder.getChildFile ("Bank");
    bank.createDirectory();
    bank.getChildFile ("oto.ini").replaceWithText ("a.wav=a,0,0,0,0,0\n");
    s.controller.getVoiceForSelected();
    s.controller.addFromLibrary (app::MediaKind::voicebank, bank);
    CHECK (used == 1);
    CHECK (voice == "Bank");
    REQUIRE (singers.size() == 1);
    CHECK (singers[0] == s.song.getGenerator (0).getName());

    // Asked for by no singer, it is a new one.
    s.controller.libraryOpened();
    s.controller.addFromLibrary (app::MediaKind::voicebank, bank);
    CHECK (s.song.getNumGenerators() == 2);
    CHECK (used == 2);
    CHECK (singers.isEmpty());
}

TEST_CASE ("An export is missing the singers with notes in it and no voicebank", "[first-song]")
{
    Setup s;
    const auto missing = [&s] (double from = 0.0, double to = 100.0)
    {
        juce::StringArray names;
        for (const auto& singer : app::singersMissingFrom (s.song, { from, to }))
            names.add (singer.getName());
        return names.joinIntoString (",");
    };

    auto main = s.addSinger ("Main");
    auto pattern = main.getPattern (0);
    auto synth = s.song.addGenerator ("Synth", G::synthType, nullptr);
    CHECK (missing().isEmpty());   // not on the playlist

    s.song.getPlaylist().addClip (main, pattern, 8.0, nullptr);
    CHECK (missing().isEmpty());   // nothing to sing

    pattern.addNote (0.0, 1.0, 60, 100, nullptr);
    CHECK (missing() == "Main");
    CHECK (missing (0.0, 8.0).isEmpty());
    CHECK (missing (9.0, 10.0) == "Main");

    main.setMuted (true, nullptr);
    CHECK (missing().isEmpty());
    main.setMuted (false, nullptr);
    synth.setSoloed (true);
    CHECK (missing().isEmpty());
    synth.setSoloed (false);

    main.setVoicebankFolder (s.folder, nullptr);
    CHECK (missing().isEmpty());
}

TEST_CASE ("A message is as tall as its text", "[first-song]")
{
    juce::Component parent;
    parent.setSize (366, 600);
    app::TransientMessage message;
    parent.addChildComponent (message);
    message.setArea (parent.getLocalBounds());

    message.show ("Short", "Choose...", [] {});
    const auto oneLine = message.getHeight();

    message.show (juce::String::repeatedString ("a voicebank that was not found ", 8), "Choose...", [] {});
    CHECK (message.getHeight() > oneLine + 40);
    CHECK (parent.getLocalBounds().contains (message.getBounds()));

    // Its button is under the text then, not beside it.
    for (auto* child : message.getChildren())
        CHECK (child->getY() > message.getHeight() / 2);

    message.show ("Short", "Choose...", [] {});
    CHECK (message.getHeight() == oneLine);
}
