// The UTAU voicebank reader (src/voice/Voicebank.h): text encodings, the
// vowel a lyric ends on, note names, and which oto.ini alias sings a lyric.
//
// Every string with kana in it is spelled out in UTF-8 bytes, so the file
// compiles the same whatever the compiler's source encoding.

#include <catch2/catch_test_macros.hpp>

#include "model/Singing.h"
#include "model/SongModel.h"
#include "voice/UtauLayout.h"
#include "voice/Voicebank.h"

namespace
{

using carve::voice::Voicebank;

juce::String u8 (const char* utf8)  { return juce::String (juce::CharPointer_UTF8 (utf8)); }

const auto ka  = u8 ("\xe3\x81\x8b");              // か
const auto a   = u8 ("\xe3\x81\x82");              // あ
const auto kya = u8 ("\xe3\x81\x8d\xe3\x82\x83");  // きゃ
const auto n   = u8 ("\xe3\x82\x93");              // ん
const auto KA  = u8 ("\xe3\x82\xab");              // カ
const auto kaa = u8 ("\xe3\x81\x8b\xe3\x83\xbc");  // かー

// A voicebank on disk with this oto.ini (and, optionally, prefix.map).
struct TempBank
{
    explicit TempBank (const juce::String& oto, const juce::MemoryBlock* rawOto = nullptr)
    {
        folder.createDirectory();

        if (rawOto != nullptr)
            folder.getChildFile ("oto.ini").replaceWithData (rawOto->getData(), rawOto->getSize());
        else
            folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");
    }

    ~TempBank()  { folder.deleteRecursively(); }

    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("carve-voicebank-test", "", false);
};

} // namespace

TEST_CASE ("vowelOf reads the vowel a lyric ends on", "[voicebank]")
{
    using carve::voice::vowelOf;

    CHECK (vowelOf (ka) == "a");
    CHECK (vowelOf (kya) == "a");       // a small kana is the vowel
    CHECK (vowelOf (n) == "n");
    CHECK (vowelOf (KA) == "a");        // katakana too
    CHECK (vowelOf (kaa) == "a");       // ー lengthens what came before
    CHECK (vowelOf ("ka") == "a");      // romaji
    CHECK (vowelOf ("n") == "n");
    CHECK (vowelOf ("k").isEmpty());
    CHECK (vowelOf ({}).isEmpty());
}

TEST_CASE ("midiNoteFromName reads UTAU note names with C4 as 60", "[voicebank]")
{
    using carve::voice::midiNoteFromName;

    CHECK (midiNoteFromName ("C4") == 60);
    CHECK (midiNoteFromName ("A4") == 69);
    CHECK (midiNoteFromName ("C#4") == 61);
    CHECK (midiNoteFromName ("B7") == 107);
    CHECK (midiNoteFromName ("C-1") == 0);
    CHECK (midiNoteFromName ("H4") == -1);
    CHECK (midiNoteFromName ("C") == -1);
}

TEST_CASE ("voicebank text is UTF-8 when it is valid UTF-8, Shift_JIS otherwise", "[voicebank]")
{
    // か in Shift_JIS is 0x82 0xA9: not valid UTF-8.
    const juce::uint8 sjis[] = { 0x82, 0xa9 };
    CHECK (carve::voice::decodeVoicebankText (juce::MemoryBlock (sjis, sizeof (sjis))) == ka);

    // The same character in UTF-8, with and without a BOM.
    const juce::uint8 utf8[] = { 0xe3, 0x81, 0x8b };
    const juce::uint8 bom[] = { 0xef, 0xbb, 0xbf, 0xe3, 0x81, 0x8b };
    CHECK (carve::voice::decodeVoicebankText (juce::MemoryBlock (utf8, sizeof (utf8))) == ka);
    CHECK (carve::voice::decodeVoicebankText (juce::MemoryBlock (bom, sizeof (bom))) == ka);
}

TEST_CASE ("an oto.ini line is read field by field", "[voicebank]")
{
    TempBank bank ("_ka.wav=" + ka + ",24,56,-73,5,20\n"
                   + a + ".wav=,10,20,0,30,40\n");

    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);
    CHECK (error.isEmpty());
    CHECK (loaded->getNumAliases() == 2);

    const auto* entry = loaded->find (ka);
    REQUIRE (entry != nullptr);
    CHECK (entry->file == bank.folder.getChildFile ("_ka.wav"));
    CHECK (entry->offsetMs == 24.0);
    CHECK (entry->consonantMs == 56.0);
    CHECK (entry->cutoffMs == -73.0);
    CHECK (entry->preutterMs == 5.0);
    CHECK (entry->overlapMs == 20.0);

    // An empty alias is the file's own name.
    CHECK (loaded->find (a) != nullptr);
}

TEST_CASE ("a Shift_JIS oto.ini is read", "[voicebank]")
{
    // "_か.wav=か,1,2,3,4,5" in Shift_JIS.
    const juce::uint8 line[] = { '_', 0x82, 0xa9, '.', 'w', 'a', 'v', '=', 0x82, 0xa9,
                                 ',', '1', ',', '2', ',', '3', ',', '4', ',', '5', '\n' };
    const juce::MemoryBlock raw (line, sizeof (line));
    TempBank bank ({}, &raw);

    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);

    const auto* entry = loaded->find (ka);
    REQUIRE (entry != nullptr);
    CHECK (entry->file.getFileName() == "_" + ka + ".wav");
}

TEST_CASE ("a lyric is sung by the connected alias when it follows on, the CV one otherwise", "[voicebank]")
{
    // A bank with both kinds, the way a singer with CV and VCV banks merges.
    TempBank bank ("ka.wav=" + ka + ",0,0,0,0,0\n"
                   "ka_start.wav=- " + ka + ",0,0,0,0,0\n"
                   "a_ka.wav=a " + ka + ",0,0,0,0,0\n");

    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);

    auto aliasFor = [&] (const juce::String& lyric, const juce::String& previous)
    {
        const auto* entry = loaded->resolve (lyric, previous, 60);
        return entry != nullptr ? entry->alias : juce::String ("(none)");
    };

    CHECK (aliasFor (ka, a) == "a " + ka);         // after あ: the connected sound
    CHECK (aliasFor (ka, {}) == "- " + ka);        // a phrase start
    CHECK (aliasFor (ka, n) == ka);                // no "n か" recorded: the CV one
    CHECK (aliasFor ("a " + ka, {}) == "a " + ka); // typed as an alias: taken as typed
    CHECK (aliasFor (a, {}) == "(none)");          // nothing sings あ
}

TEST_CASE ("romaji becomes the kana it spells", "[voicebank]")
{
    using carve::voice::romajiToKana;

    CHECK (romajiToKana ("ka") == ka);
    CHECK (romajiToKana ("kya") == kya);
    CHECK (romajiToKana ("KA") == ka);
    CHECK (romajiToKana ("nn") == n);
    CHECK (romajiToKana ("kaa") == ka + a);
    CHECK (romajiToKana ("ka-") == kaa);
    CHECK (romajiToKana ("kka") == u8 ("\xe3\x81\xa3") + ka);   // っか
    CHECK (romajiToKana ("shi") == u8 ("\xe3\x81\x97"));         // し
    CHECK (romajiToKana (ka).isEmpty());                          // already kana
    CHECK (romajiToKana ("x1").isEmpty());
}

TEST_CASE ("a romaji lyric sings the kana recording", "[voicebank]")
{
    TempBank bank ("ka.wav=" + ka + ",0,0,0,0,0\n"
                   "a_ka.wav=a " + ka + ",0,0,0,0,0\n");

    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);

    CHECK (loaded->resolve ("ka", {}, 60)->alias == ka);
    CHECK (loaded->resolve ("ka", "a", 60)->alias == "a " + ka);   // the vowel of a romaji lyric too
}

TEST_CASE ("prefix.map picks the register's recording first", "[voicebank]")
{
    TempBank bank (ka + ".wav=" + ka + ",0,0,0,0,0\n"
                   + ka + "_hi.wav=" + ka + "_H,0,0,0,0,0\n");
    bank.folder.getChildFile ("prefix.map").replaceWithText ("C5\t\t_H\nC4\t\t\n", false, false, "\n");

    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);

    CHECK (loaded->resolve (ka, {}, 72)->alias == ka + "_H");   // C5: the high recording
    CHECK (loaded->resolve (ka, {}, 60)->alias == ka);          // C4: no suffix
}

TEST_CASE ("character.yaml's subbanks pick the register where there is no prefix.map", "[voicebank]")
{
    // Which take of か a bank of three sings on a note, by its suffix.
    const auto takes = [] (const juce::String& yaml, const std::vector<int>& notes, const char* prefixMap = nullptr)
    {
        TempBank bank (ka + ".wav=" + ka + ",0,0,0,0,0\n"
                       + ka + ".wav=" + ka + "_L,0,0,0,0,0\n"
                       + ka + ".wav=" + ka + "_H,0,0,0,0,0\n");
        bank.folder.getChildFile ("character.yaml").replaceWithText (yaml, false, false, "\n");

        if (prefixMap != nullptr)
            bank.folder.getChildFile ("prefix.map").replaceWithText (prefixMap, false, false, "\n");

        juce::String error;
        const auto loaded = Voicebank::load (bank.folder, error);
        juce::StringArray out;

        if (loaded != nullptr)
            for (const auto note : notes)
                out.add (loaded->lookupAt (ka, note)->alias.fromFirstOccurrenceOf (ka, false, false));

        return out.joinIntoString (",");
    };

    const juce::String plain ("subbanks:\n"
                              "- color: \"\"\n  prefix: \"\"\n  suffix: _L\n  tone_ranges:\n  - C1-B3\n"
                              "- color: \"\"\n  prefix: \"\"\n  suffix: _H\n  tone_ranges:\n  - F4-B7\n");

    // A note in no range takes the nearest: 61 is 2 from B3 and 4 from F4.
    CHECK (takes (plain, { 0, 59, 61, 64, 65, 127 }) == "_L,_L,_L,_H,_H,_H");

    // A prefix.map comes first, and one with nothing in it is not there.
    CHECK (takes (plain, { 48, 72 }, "C5\t\t_L\n") == ",_L");
    CHECK (takes (plain, { 48, 72 }, "") == "_L,_H");

    // The ways people write the same thing.
    CHECK (takes ("name: x\r\nsubbanks:   # by hand\r\n"
                  "  - suffix: '_L'  # low\r\n    tone_ranges: [C1-A#2, \"B2-B3\"]\r\n"
                  "\r\n"
                  "  -\r\n    tone_ranges:\r\n      - F4-A#4\r\n      - 'B4-B7'\r\n    suffix: \"_H\"\r\n"
                  "portrait: a.png\r\n", { 47, 59, 65, 71 }) == "_L,_L,_H,_H");
    CHECK (takes ("subbanks:\n- suffix: _L\n  tone_ranges: [C1-B2,\n    C3-B3]\n- suffix: _H\n  tone_ranges: C4\n", { 59, 60 }) == "_L,_H");
    CHECK (takes ("subbanks:\n- suffix: _L\n  tone_ranges:\n  - B3-C-1\n- suffix: _H\n  tone_ranges:\n  - C4-B9\n", { 0, 60, 127 })
           == "_L,_H,_H");
    CHECK (takes ("subbanks:\n- suffix: _H\n", { 60 }) == "_H");

    // A voice colour is not sung unless it is all there is.
    CHECK (takes ("subbanks:\n- color: power\n  suffix: _H\n  tone_ranges:\n  - C1-B7\n"
                  "- color: ''\n  prefix: ''\n  suffix: ''\n  tone_ranges:\n  - C1-B7\n", { 60 }).isEmpty());
    CHECK (takes ("subbanks:\n- color: power\n  suffix: _H\n  tone_ranges:\n  - C1-B7\n"
                  "- color: soft\n  suffix: _L\n  tone_ranges:\n  - C1-B7\n", { 60 }) == "_H");

    // Broken: what can be read is, and the bank loads either way.
    CHECK (takes ("subbanks:\n- suffix: _L\n  tone_ranges: [C1-B3\n- suffix: _H\n  tone_ranges:\n  - H9-??\n  - C99999999999-B7\n  - C4-B7\n",
                  { 59, 60 }) == "_L,_H");

    for (const auto* broken : { "", "subbanks:", "subbanks: []\n", "subbanks:\n  suffix: _H\n", "subbanks:\n- \n- - -\n: :\n",
                                "subbanks:\n- suffix: \"\n  tone_ranges: ]\n", "subbanks:\n[[[\n- [\n" })
    {
        INFO (broken);
        CHECK (takes (broken, { 60 }).isEmpty());
    }
}

TEST_CASE ("a voice colour is sung from its own subbanks", "[voicebank]")
{
    TempBank bank (ka + ".wav=" + ka + ",0,0,0,0,0\n"
                   + ka + ".wav=" + ka + "_P,0,0,0,0,0\n"
                   + a + ".wav=" + a + ",0,0,0,0,0\n");
    bank.folder.getChildFile ("character.yaml").replaceWithText ("subbanks:\n- color: ''\n  suffix: ''\n  tone_ranges:\n  - C1-B7\n"
                                                                 "- color: Power\n  suffix: _P\n  tone_ranges:\n  - C1-B7\n");
    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);
    CHECK (loaded->getColours() == juce::StringArray { "", "Power" });

    const auto power = loaded->colourNamed ("Power");
    CHECK (power == 1);
    CHECK (loaded->colourNamed ({}) == 0);
    CHECK (loaded->colourNamed ("Whisper") == 0);   // another singer's

    CHECK (loaded->resolve (ka, {}, 60)->alias == ka);
    CHECK (loaded->resolve (ka, {}, 60, power)->alias == ka + "_P");
    CHECK (loaded->resolve (a, {}, 60, power)->alias == a);   // not recorded in it: the bank's own

    // As the synthesiser asks for it.
    carve::voice::utau::NoteInput input;
    input.lyric = ka;
    input.lengthMs = 500.0;
    input.colour = power;
    const auto layout = carve::voice::utau::layoutNote (*loaded, input);
    REQUIRE (layout.main);
    CHECK (layout.main->entry.alias == ka + "_P");
}

TEST_CASE ("a note's voice colour is its own, or the generator's", "[voicebank]")
{
    auto song = carve::model::Song::create ("Colours");
    auto generator = song.addGenerator ("Singer", carve::model::Generator::utauType, nullptr);
    auto note = generator.addPattern ("P", 4.0, nullptr).addNote (0.0, 1.0, 60, 100, nullptr);
    CHECK (! note.getSingColour());
    CHECK (generator.getVoiceColour().isEmpty());

    TempBank bank (ka + ".wav=" + ka + ",0,0,0,0,0\n");
    bank.folder.getChildFile ("character.yaml").replaceWithText ("subbanks:\n- color: ''\n- color: Power\n  suffix: _P\n");
    juce::String error;
    const auto loaded = Voicebank::load (bank.folder, error);
    REQUIRE (loaded != nullptr);
    const auto colour = [&] { return carve::model::singing::colourOf (*loaded, note, generator.getVoiceColour()); };

    juce::UndoManager undo;
    generator.setVoiceColour ("Power", &undo);
    CHECK (colour() == 1);

    // The bank's own voice, said of one note, is not nothing said of it.
    undo.beginNewTransaction();
    note.setSingColour (juce::String(), &undo);
    CHECK (colour() == 0);

    undo.undo();
    CHECK (! note.getSingColour());
    CHECK (colour() == 1);
    undo.undo();
    CHECK (! generator.state.hasProperty (carve::model::ids::voiceColour));
}

TEST_CASE ("a shared voicebank is read again when its character.yaml or prefix.map changes", "[voicebank]")
{
    TempBank bank (ka + ".wav=" + ka + ",0,0,0,0,0\n"
                   + ka + "_hi.wav=" + ka + "_H,0,0,0,0,0\n");
    const auto yaml = bank.folder.getChildFile ("character.yaml"), map = bank.folder.getChildFile ("prefix.map");
    juce::String error;

    const auto before = Voicebank::loadShared (bank.folder, error);
    REQUIRE (before != nullptr);
    CHECK (before->lookupAt (ka, 60)->alias == ka);
    CHECK (Voicebank::loadShared (bank.folder, error) == before);

    // Their times set by hand: two writes can fall in one tick of the clock.
    yaml.replaceWithText ("subbanks:\n- suffix: _H\n  tone_ranges:\n  - C1-B7\n");
    REQUIRE (yaml.setLastModificationTime (juce::Time (2026, 0, 1, 0, 0)));
    const auto added = Voicebank::loadShared (bank.folder, error);
    REQUIRE (added != nullptr);
    CHECK (added->lookupAt (ka, 60)->alias == ka + "_H");
    CHECK (Voicebank::loadShared (bank.folder, error) == added);

    yaml.replaceWithText ("subbanks: []\n");
    REQUIRE (yaml.setLastModificationTime (juce::Time (2026, 0, 2, 0, 0)));
    const auto changed = Voicebank::loadShared (bank.folder, error);
    REQUIRE (changed != nullptr);
    CHECK (changed->lookupAt (ka, 60)->alias == ka);

    map.replaceWithText ("C4\t\t_H\n");
    const auto mapped = Voicebank::loadShared (bank.folder, error);
    REQUIRE (mapped != nullptr);
    CHECK (mapped->lookupAt (ka, 60)->alias == ka + "_H");
}

TEST_CASE ("a note's lyric is stored only when set", "[voicebank]")
{
    juce::ValueTree tree (carve::model::ids::NOTE);
    carve::model::Note note (tree);

    CHECK (note.getLyric().isEmpty());

    note.setLyric ("  " + ka + " ", nullptr);
    CHECK (note.getLyric() == ka);

    note.setLyric ("   ", nullptr);
    CHECK (! tree.hasProperty (carve::model::ids::lyric));
}

TEST_CASE ("a singer's voice settings are clamped and stored only when not the default", "[voicebank]")
{
    using carve::model::Generator;
    namespace ids = carve::model::ids;

    juce::ValueTree tree (ids::GENERATOR);
    Generator generator (tree);

    CHECK (generator.getVoiceStyle() == Generator::VoiceStyle {});

    generator.setVoiceStyleValue (ids::voiceGender, 250.0, nullptr);
    generator.setVoiceStyleValue (ids::voiceBreath, 80.0, nullptr);
    CHECK (generator.getVoiceStyle().gender == 100.0);
    CHECK (generator.getVoiceStyle().breath == 80.0);

    generator.setVoiceStyleValue (ids::voiceBreath, 50.0, nullptr);   // back to as recorded
    CHECK (! tree.hasProperty (ids::voiceBreath));

    // Levels are evened out unless asked not to, as UTAU's P86.
    CHECK (generator.getVoiceStyle().normalize == 86.0);
    generator.setVoiceStyleValue (ids::voiceNormalize, 0.0, nullptr);
    CHECK (generator.getVoiceStyle().normalize == 0.0);
    generator.setVoiceStyleValue (ids::voiceNormalize, 86.0, nullptr);
    CHECK (! tree.hasProperty (ids::voiceNormalize));

    // The level, in dB, either way.
    generator.setVoiceStyleValue (ids::voiceGain, 40.0, nullptr);
    CHECK (generator.getVoiceStyle().gain == 24.0);
    generator.setVoiceStyleValue (ids::voiceGain, -6.0, nullptr);
    CHECK (generator.getVoiceStyle().gain == -6.0);
    generator.setVoiceStyleValue (ids::voiceGain, 0.0, nullptr);
    CHECK (! tree.hasProperty (ids::voiceGain));

    juce::UndoManager um;
    generator.setVoiceStyleValue (ids::voiceModulation, 40.0, &um);
    um.undo();
    CHECK (generator.getVoiceStyle().modulation == 0.0);
}

TEST_CASE ("consonantsOf names a lyric's first consonant the way VC aliases do", "[voicebank][cvvc]")
{
    using carve::voice::consonantsOf;

    const auto shi = u8 ("\xe3\x81\x97");              // し
    const auto tsu = u8 ("\xe3\x81\xa4");              // つ
    const auto ji  = u8 ("\xe3\x81\x98");              // じ
    const auto fu  = u8 ("\xe3\x81\xb5");              // ふ
    const auto SHI = u8 ("\xe3\x82\xb7");              // シ

    CHECK (consonantsOf (ka)[0] == "k");
    CHECK (consonantsOf (shi)[0] == "sh");
    CHECK (consonantsOf (shi).contains ("s"));
    CHECK (consonantsOf (SHI)[0] == "sh");             // katakana
    CHECK (consonantsOf (tsu)[0] == "ts");
    CHECK (consonantsOf (ji)[0] == "j");
    CHECK (consonantsOf (fu)[0] == "f");
    CHECK (consonantsOf (kya)[0] == "ky");
    CHECK (consonantsOf (kya).contains ("k"));         // or its plain consonant
    CHECK (consonantsOf (n) == juce::StringArray { "n" });
    CHECK (consonantsOf ("ka")[0] == "k");             // romaji
    CHECK (consonantsOf (a).isEmpty());                // a vowel has none
    CHECK (consonantsOf ({}).isEmpty());
}

TEST_CASE ("a CVVC bank's VC part ends a note that runs into a consonant", "[voicebank][cvvc]")
{
    const auto shi = u8 ("\xe3\x81\x97");              // し

    TempBank cvvc ("ka.wav=" + ka + ",0,0,0,0,0\n"
                   "a.wav=" + a + ",0,0,0,0,0\n"
                   "a_k.wav=a k,0,0,0,0,0\n"
                   "a_s.wav=a s,0,0,0,0,0\n"
                   "a_n.wav=a n,0,0,0,0,0\n");
    juce::String error;
    const auto bank = Voicebank::load (cvvc.folder, error);
    REQUIRE (bank != nullptr);

    auto vcFor = [&] (const juce::String& lyric, const juce::String& next)
    {
        const auto* entry = bank->resolveVC (lyric, next, 60);
        return entry != nullptr ? entry->alias : juce::String ("(none)");
    };

    CHECK (vcFor (a, ka) == "a k");
    CHECK (vcFor (ka, ka) == "a k");                   // the vowel of か
    CHECK (vcFor ("ka", "ka") == "a k");               // romaji both sides
    CHECK (vcFor (a, shi) == "a s");                   // no "a sh": the next name for it
    CHECK (vcFor (a, n) == "a n");
    CHECK (vcFor (a, a) == "(none)");                  // a vowel next: nothing between
    CHECK (vcFor (n, ka) == "(none)");                 // no "n k" recorded
    CHECK (vcFor (a, "a " + ka) == "(none)");          // typed as an alias: as typed

    // With the connected recording as well, that is what sings the pair.
    TempBank both ("a_k.wav=a k,0,0,0,0,0\n"
                   "a_ka.wav=a " + ka + ",0,0,0,0,0\n");
    const auto vcv = Voicebank::load (both.folder, error);
    REQUIRE (vcv != nullptr);
    CHECK (vcv->resolveVC (a, ka, 60) == nullptr);
}

TEST_CASE ("a note's recordings are placed as UTAU places them, a CVVC bank's VC included", "[voicebank][cvvc]")
{
    namespace utau = carve::voice::utau;

    // offset, consonant, cutoff, preutterance, overlap
    TempBank cvvc ("ka.wav=" + ka + ",0,120,0,80,20\n"
                   "a.wav=" + a + ",0,60,0,40,10\n"
                   "a_k.wav=a k,0,150,0,100,30\n");
    juce::String error;
    const auto bank = Voicebank::load (cvvc.folder, error);
    REQUIRE (bank != nullptr);

    utau::NoteInput note;
    note.lyric = a;
    note.lengthMs = 500.0;
    note.hasNext = true;
    note.nextLyric = ka;
    note.nextStartMs = 500.0;

    const auto layout = utau::layoutNote (*bank, note);
    REQUIRE (layout.main);
    REQUIRE (layout.vc);
    CHECK (layout.vc->entry.alias == "a k");

    // The VC's consonant starts with the next note's sound (500 - 80).
    CHECK (layout.vc->anchorMs == 420.0);
    CHECK (layout.vc->startMs() == 320.0);
    CHECK (layout.vc->endMs == 440.0);                       // into the next one's overlap
    CHECK (layout.main->endMs == 320.0 + 30.0);              // under the VC's head
    CHECK (layout.main->startMs() == -40.0);
    CHECK (layout.main->consonantEndMs() == 20.0);           // 60 ms of consonant from -40

    // A short note: the VC takes at most half of the CV before it.
    note.lengthMs = note.nextStartMs = 200.0;
    const auto shortLayout = utau::layoutNote (*bank, note);
    REQUIRE (shortLayout.vc);
    CHECK (shortLayout.vc->anchorMs == 120.0);
    CHECK (shortLayout.vc->preutterMs - shortLayout.vc->overlapMs <= 60.0 + 1.0e-9);

    // The note's own offsets: the consonant twice as long stretches its
    // preutterance and consonant alike, and the preutterance offset adds on.
    note.lengthMs = note.nextStartMs = 500.0;
    note.timing = { 100, 10, 0 };
    const auto stretched = utau::layoutNote (*bank, note);
    REQUIRE (stretched.main);
    CHECK (stretched.main->startMs() == -(40.0 * 2.0 + 10.0));
    CHECK (stretched.main->consonantEndMs() == -90.0 + 120.0);

    // Nothing for a lyric the bank cannot sing.
    note.lyric = "zzz";
    CHECK (! utau::layoutNote (*bank, note).main);
}

TEST_CASE ("each timing offset moves only its own edge, as the note asks for it", "[voicebank]")
{
    namespace utau = carve::voice::utau;
    carve::voice::OtoEntry entry;
    entry.preutterMs = 120.0;
    entry.overlapMs = 40.0;
    entry.consonantMs = 90.0;

    const auto plain = utau::askedEdges (entry, 0.0, {});
    CHECK (plain.startMs == -120.0);
    CHECK (plain.overlapEndMs == -80.0);
    CHECK (plain.consonantEndMs == -30.0);

    // The overlap moves only its own edge.
    const auto overlap = utau::askedEdges (entry, 0.0, { 0, 0, 25 });
    CHECK (overlap.startMs == plain.startMs);
    CHECK (overlap.consonantEndMs == plain.consonantEndMs);
    CHECK (overlap.overlapEndMs == plain.overlapEndMs + 25.0);

    // The preutterance moves the start, a millisecond for a millisecond,
    // and the other two with it, as they are measured from it.
    const auto pre = utau::askedEdges (entry, 0.0, { 0, 30, 0 });
    CHECK (pre.startMs == plain.startMs - 30.0);
    CHECK (pre.overlapEndMs - pre.startMs == plain.overlapEndMs - plain.startMs);
    CHECK (pre.consonantEndMs - pre.startMs == plain.consonantEndMs - plain.startMs);

    // The consonant twice as long: the stretched part is preutterance too.
    const auto twice = utau::askedEdges (entry, 0.0, { 100, 0, 0 });
    CHECK (twice.startMs == -240.0);
    CHECK (twice.consonantEndMs == -60.0);
}
