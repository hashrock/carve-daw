// A Modelled Voice's part given to a UTAU singer, and back: the notes, the
// words as the new singer can sing them, and everything the track had.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "model/SingerSwap.h"
#include "model/Singing.h"
#include "voice/VocalScore.h"
#include "voice/Voicebank.h"

using namespace carve;
using namespace carve::model;

namespace
{
juce::String u8 (const char* text)  { return juce::String (juce::CharPointer_UTF8 (text)); }

struct Bank
{
    explicit Bank (const juce::String& oto, const juce::String& character = {})
    {
        folder.createDirectory();
        folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");

        if (character.isNotEmpty())
            folder.getChildFile ("character.yaml").replaceWithText (character);
    }

    ~Bank()  { folder.deleteRecursively(); }

    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("carve-swap-test", "", false);
};

struct Part
{
    Song song = Song::create ("Swap");
    juce::UndoManager um;
    Generator singer;
    Pattern pattern;

    explicit Part (const char* type)
        : singer (song.addGenerator ("Vox", type, nullptr)), pattern (singer.addPattern ("A", 8.0, nullptr))
    {
    }

    void sing (double start, double length, const char* lyric, int pitch = 60)
    {
        pattern.addNote (start, length, pitch, 90, nullptr).setLyric (u8 (lyric), nullptr);
    }

    void swapTo (const char* type)
    {
        um.beginNewTransaction();
        singer.replaceInstrument (type, nullptr, &um);
    }

    // "start+length lyric", in the order they are sung.
    juce::StringArray sung() const
    {
        auto notes = pattern.getNotes();
        std::stable_sort (notes.begin(), notes.end(), [] (const Note& a, const Note& b) { return a.getStart() < b.getStart(); });
        juce::StringArray out;

        for (const auto& note : notes)
            out.add (juce::String (note.getStart()) + "+" + juce::String (note.getLength()) + " " + note.getLyric());

        return out;
    }
};
}

TEST_CASE ("A modelled voice's part goes to a UTAU singer with a note for each mora", "[singer-swap]")
{
    Part part (Generator::vocalModelType);
    part.sing (0.0, 1.0, "か");
    part.sing (1.0, 1.0, "さん");
    part.sing (2.0, 1.0, "きゃー");
    part.sing (3.0, 1.0, "ー");
    part.sing (4.0, 1.0, "かっ");
    part.sing (5.0, 1.0, "ka");
    part.sing (6.0, 1.5, "とーい");
    part.pattern.addNote (7.5, 0.5, 60, 90, nullptr);   // no lyric: あ for both

    part.swapTo (Generator::utauType);

    CHECK (part.singer.getType() == Generator::utauType);
    CHECK (part.sung() == juce::StringArray { u8 ("0+1 か"), u8 ("1+0.5 さ"), u8 ("1.5+0.5 ん"), u8 ("2+1 きゃ"), u8 ("3+1 あ"),
                                              u8 ("4+0.5 か"), u8 ("4.5+0.5 っ"), "5+1 ka", u8 ("6+1 と"), u8 ("7+0.5 い"), "7.5+0.5 " });

    for (const auto& note : part.pattern.getNotes())
    {
        CHECK (note.getPitch() == 60);
        CHECK (note.getVelocity() == 90);
    }
}

TEST_CASE ("Every kana of a modelled voice's part finds its recording in a voicebank", "[singer-swap]")
{
    const Bank files (u8 ("1.wav=さ,0,80,-300,50,10\n2.wav=ん,0,80,-300,50,10\n3.wav=と,0,80,-300,50,10\n4.wav=う,0,80,-300,50,10\n"));
    juce::String error;
    const auto bank = voice::Voicebank::load (files.folder, error);
    REQUIRE (bank != nullptr);

    Part part (Generator::vocalModelType);
    part.sing (0.0, 1.0, "さん");
    part.sing (1.0, 1.0, "トー");
    part.sing (2.0, 1.0, "とう");
    CHECK (bank->resolve (u8 ("さん"), {}, 60) == nullptr);

    // Katakana is left as it was written unless the note has to be cut.
    part.pattern.getNote (1).setLyric (u8 ("とー"), nullptr);
    part.swapTo (Generator::utauType);

    for (const auto& note : part.pattern.getNotes())
    {
        INFO (note.getLyric().toStdString());
        CHECK (bank->resolve (note.getLyric(), {}, 60) != nullptr);
    }
}

TEST_CASE ("English is written the same for both singers", "[singer-swap]")
{
    Part part (Generator::vocalModelEnType);
    part.sing (0.0, 1.0, "hello");
    part.sing (1.0, 1.0, "+");
    part.sing (2.0, 1.0, "[hh ah l ow]");
    const auto before = part.sung();

    part.swapTo (Generator::utauType);
    CHECK (part.sung() == before);

    part.swapTo (Generator::vocalModelEnType);
    CHECK (part.sung() == before);
}

TEST_CASE ("A UTAU part goes to the modelled voice without its connected aliases", "[singer-swap]")
{
    Part part (Generator::utauType);
    part.sing (0.0, 1.0, "- か");
    part.sing (1.0, 1.0, "a さ");
    part.sing (2.0, 1.0, "ん");
    part.sing (3.0, 1.0, "a R");   // a breath out: nothing either sings
    part.swapTo (Generator::vocalModelType);

    CHECK (part.sung() == juce::StringArray { u8 ("0+1 か"), u8 ("1+1 さ"), u8 ("2+1 ん"), "3+1 a R" });
}

TEST_CASE ("A swapped singer keeps its track, undoes in one step, and is saved as swapped", "[singer-swap][undo]")
{
    const Bank files (u8 ("1.wav=さ,0,80,-300,50,10\n"));
    Part part (Generator::vocalModelType);
    part.sing (0.0, 1.0, "さん");
    part.song.getPlaylist().addClip (part.singer, part.pattern, 4.0, nullptr);
    part.singer.setVolumeDb (-11.0f, nullptr);
    part.singer.setPan (0.25f, nullptr);
    part.singer.setMuted (true, nullptr);
    part.singer.setGroupId (part.song.addGroup ("Bus", nullptr).getId(), nullptr);
    part.singer.getEffectChain().addEffect ("compressor", nullptr, nullptr);
    const auto before = part.song.state.createCopy();
    const auto group = part.singer.getGroupId();

    part.swapTo (Generator::utauType);
    part.singer.setVoicebankFolder (files.folder, &part.um);   // GeneratorController's, in the same step
    const auto swapped = part.song.state.createCopy();

    part.um.undo();
    CHECK (isSameDocument (part.song.state, before));
    part.um.redo();
    CHECK (isSameDocument (part.song.state, swapped));

    const juce::TemporaryFile file (".carve");
    REQUIRE (part.song.saveToFile (file.getFile()));
    const auto loaded = Song::loadFromFile (file.getFile());
    REQUIRE (loaded);
    const auto singer = loaded->getGenerators()[0];
    CHECK (singer.getType() == Generator::utauType);
    CHECK (singer.getVoicebankFolder() == files.folder);
    CHECK (singer.getName() == "Vox");
    CHECK (singer.getVolumeDb() == -11.0f);
    CHECK (singer.getPan() == 0.25f);
    CHECK (singer.isMuted());
    CHECK (singer.getGroupId() == group);
    CHECK (singer.getEffectChain().getEffects().size() == 1);
    REQUIRE (singer.getPattern (0).getNumNotes() == 2);
    CHECK (singer.getPattern (0).getNote (0).getLyric() == u8 ("さ"));
    CHECK (singer.getPattern (0).getNote (1).getLyric() == u8 ("ん"));
    REQUIRE (loaded->getPlaylist().getClips().size() == 1);
    CHECK (loaded->getPlaylist().getClips()[0].getPatternId() == part.pattern.getId());
    CHECK (loaded->getPlaylist().getClips()[0].getStart() == 4.0);
}

namespace
{
// The pitch the part is sung at, as the piano roll draws it.
std::optional<double> sungAt (const Part& f, double beat, double msPerBeat = 500.0)
{
    const auto line = singing::lineSegments (singing::inSingingOrder (f.pattern.getNotes()), *singing::lineVoiceOf (f.singer), msPerBeat);
    const auto own = singing::linePitchAt (line, beat, msPerBeat, false);
    return own ? std::optional<double> (*own + f.pattern.getControllerValue (Pattern::Controller::singPitch, beat)) : std::nullopt;
}

// The pitch tool, from one place to another.
void draw (Part& f, double from, double fromMidi, double to, double toMidi, double msPerBeat = 500.0)
{
    const auto notes = singing::inSingingOrder (f.pattern.getNotes());
    const auto line = singing::lineSegments (notes, *singing::lineVoiceOf (f.singer), msPerBeat);
    singing::drawPitchStroke (f.pattern, from, to, singing::polyphonicSpans (notes), [&] (double beat)
    {
        const auto own = singing::linePitchAt (line, beat, msPerBeat, false);
        return own ? (float) (fromMidi + (toMidi - fromMidi) * (beat - from) / (to - from) - *own) : 0.0f;
    }, nullptr);
}
}

TEST_CASE ("A pitch drawn by hand stays where it was drawn from singer to singer", "[singer-swap][undo]")
{
    constexpr auto pitch = Pattern::Controller::singPitch;

    for (const auto* first : { Generator::vocalModelType, Generator::utauType })
    {
        INFO (first);
        Part f (first);
        f.song.setTempo (90.0, nullptr);   // the glides and scoops are in seconds
        constexpr double msPerBeat = 60000.0 / 90.0;
        f.sing (0, 1, "か");
        f.sing (1, 1, first == Generator::utauType ? "さ" : "さん", 64);
        f.sing (2, 2, "ら", 60);
        f.sing (5, 1, "ら", 67);
        draw (f, 0.5, 59.0, 2.5, 63.0, msPerBeat);
        draw (f, 5.0, 66.0, 6.0, 69.0, msPerBeat);
        const auto before = f.song.state.createCopy();
        const auto* second = first == Generator::utauType ? Generator::vocalModelType : Generator::utauType;

        for (const auto* type : { second, first, second })
        {
            INFO (type);
            f.swapTo (type);

            // On the pitch tool's own points; between them, a glide is only as
            // near as the straight lines between those.
            for (int k = 0; k <= 256; ++k)
            {
                const auto a = 0.5 + k / 128.0, b = 5.0 + k / 256.0;
                INFO (a << " and " << b);
                CHECK (*sungAt (f, a, msPerBeat) == Catch::Approx (59.0 + 4.0 * k / 256.0).margin (k % 2 == 0 ? 0.003 : 0.1));
                CHECK (*sungAt (f, b, msPerBeat) == Catch::Approx (66.0 + 3.0 * k / 256.0).margin (k % 4 == 0 ? 0.003 : 0.1));
            }

            // What was left to the singer is the new one's to sing its own way.
            for (auto beat : { 0.0, 0.25, 0.49, 2.51, 3.0, 4.5, 4.99, 6.01, 7.0 })
                CHECK (f.pattern.getControllerValue (pitch, beat) == 0.0f);
        }

        for (int i = 0; i < 3; ++i)
            f.um.undo();

        CHECK (f.song.state.isEquivalentTo (before));
    }
}

TEST_CASE ("A swap leaves a chord's bend, a resting pitch and another instrument's notes alone", "[singer-swap]")
{
    constexpr auto pitch = Pattern::Controller::singPitch;
    Part f (Generator::vocalModelType);
    f.sing (0, 2, "か", 60);
    f.sing (0, 2, "か", 64);
    f.sing (2, 2, "か", 62);
    f.pattern.replaceControllerPoints (pitch, 0.0, 8.0, { { 0.0, 1.0f }, { 1.5, -2.0f }, { 1.75, 0.0f } }, nullptr);
    const auto drawn = f.pattern.getControllerPoints (pitch);
    f.swapTo (Generator::utauType);

    for (double beat = 0.0; beat <= 4.0; beat += 1.0 / 128.0)
        CHECK (f.pattern.getControllerValue (pitch, beat) == Catch::Approx (Pattern::valueOn (drawn, beat)).margin (1.0e-5));

    // By way of an instrument that does not sing, or between the modelled
    // ones, the curve is only carried.
    const auto points = f.pattern.getControllerPoints (pitch).size();
    f.swapTo (Generator::synthType);
    CHECK (f.pattern.getControllerPoints (pitch).size() == points);
    f.swapTo (Generator::vocalModelType);
    f.swapTo (Generator::vocalModelEnType);
    CHECK (f.pattern.getControllerPoints (pitch).size() == points);
}

TEST_CASE ("The modelled singer's line is the one its knobs plan", "[singer-swap]")
{
    Part f (Generator::vocalModelType);
    f.sing (0, 2, "か", 60);
    f.sing (2, 2, "か", 67);

    auto voice = singing::lineVoiceOf (f.singer);
    REQUIRE ((voice && voice->modelled));
    CHECK (voice->modelled->strength == 1.0);
    CHECK (voice->modelled->speed == 1.0);
    CHECK (*sungAt (f, 0.0) < 59.9);   // scooped into

    juce::ValueTree knobs (ids::PLUGIN);
    knobs.setProperty (ids::type, "carveVocalModel", nullptr);
    knobs.setProperty ("strength", 0.0, nullptr);
    knobs.setProperty ("speed", 2.0, nullptr);
    f.singer.setInternalState (knobs, nullptr);
    voice = singing::lineVoiceOf (f.singer);
    CHECK (voice->modelled->strength == 0.0);
    CHECK (voice->modelled->speed == 2.0);
    CHECK (*sungAt (f, 0.0) == Catch::Approx (60.0).margin (0.01));   // as written

    f.singer.state.setProperty (ids::type, Generator::pianoType, nullptr);
    CHECK (! singing::lineVoiceOf (f.singer));
}

TEST_CASE ("The voicebank a swap starts on sings the part's language", "[singer-swap]")
{
    const Bank kana (u8 ("1.wav=さ,0,80,-300,50,10\n"));
    const Bank english ("1.wav=- b,0,80,-300,50,10\n2.wav=b ao,0,100,-400,60,20\n",
                        "default_phonemizer: OpenUtau.Plugin.Builtin.ArpasingPhonemizer\n");
    const auto gone = kana.folder.getSiblingFile ("carve-swap-no-such-bank");
    using voice::lyrics::Reading;
    using singing::findVoicebankFor;

    CHECK (findVoicebankFor ({ gone, english.folder, kana.folder }, Reading::modelled) == kana.folder);
    CHECK (findVoicebankFor ({ kana.folder, english.folder }, Reading::english) == english.folder);
    CHECK (findVoicebankFor ({ kana.folder }, Reading::english) == std::nullopt);
    CHECK (findVoicebankFor ({ gone, english.folder, kana.folder }, std::nullopt) == english.folder);
    CHECK (findVoicebankFor ({}, Reading::modelled) == std::nullopt);
}
