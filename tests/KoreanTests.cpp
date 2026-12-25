// Hangul for a UTAU singer with a Korean CVVC bank (src/voice/Korean.h): the
// pronunciation, the recordings a phrase is sung from, and the Lyrics box.

#include <catch2/catch_test_macros.hpp>

#include <rapidcheck.h>

#include "voice/Korean.h"
#include "voice/LyricText.h"
#include "voice/UtauLayout.h"

using namespace carve::voice;

namespace
{
juce::String u8 (const char* text)  { return juce::String::fromUTF8 (text); }

juce::String said (const char* written)
{
    return korean::toHangul (korean::pronounce (korean::syllablesOf (u8 (written))));
}

// A bank named as Shinome enen (KO CVVC) is, with as much as the tests sing.
struct KoreanBank
{
    KoreanBank()
    {
        folder.createDirectory();
        juce::String oto;

        for (const auto* alias : { "- a", "- eu", "a", "a a", "eu i", "i", "ga", "geu", "geo", "gi", "na", "nyeo", "la", "ra",
                                   "ha", "se", "sa", "ssa", "kka", "cha", "chi", "nga", "ya", "wa", "eu g", "eo g", "a g", "a gw",
                                   "a k", "a t", "a s", "a h", "a y", "a N", "a n", "a K", "a NG", "a ng", "a L", "N g", "N n",
                                   "NG h", "L l", "K ss", "a R", "i R", "N R", "br", "gwa" })
            oto << "x.wav=" << alias << ",100,100,-300,60,20\n";

        folder.getChildFile ("oto.ini").replaceWithText (oto, false, false, "\n");
        juce::String error;
        bank = Voicebank::load (folder, error);
    }

    ~KoreanBank()  { folder.deleteRecursively(); }

    // Each note's recordings by name, the notes half a second each.
    std::vector<juce::String> sung (const std::vector<const char*>& lyrics) const
    {
        std::vector<arpasing::SungNote> notes;

        for (size_t i = 0; i < lyrics.size(); ++i)
            notes.push_back ({ u8 (lyrics[i]), 500.0 * (double) i, 500.0, i > 0 });

        std::vector<juce::String> out;

        for (const auto& note : korean::phonesFor (*bank, notes))
        {
            juce::StringArray names;

            for (const auto& phone : note.phones)
                names.add (phone.alias + (phone.holds ? "~" : ""));

            out.push_back (names.joinIntoString (" | "));
        }

        return out;
    }

    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("carve-korean-test", "", false);
    std::shared_ptr<const Voicebank> bank;
};

using Names = std::vector<juce::String>;

// A TABI bank, as POND8 KR CVVC is laid out: with pitches, an empty oto.ini
// at the top, a folder a pitch with every alias ending in it, the ranges in
// character.yaml alone, and the breaths in a folder of their own without a
// pitch. Without, the same aliases in one oto.ini.
struct TabiBank
{
    explicit TabiBank (const juce::StringArray& pitches)
    {
        folder.createDirectory();

        if (pitches.isEmpty())
        {
            write ("oto.ini", otoOf ({}) + breaths);
        }
        else
        {
            write ("oto.ini", {});
            write ("_ETC/oto.ini", breaths);

            for (const auto& pitch : pitches)
                write (pitch + "/oto.ini", otoOf (pitch));

            write ("character.yaml", "text_file_encoding: ks_c_5601-1987\n"
                                     "subbanks:\n"
                                     "- color: \"\"\n  prefix: \"\"\n  suffix: B4\n  tone_ranges:\n  - B4-B7\n"
                                     "- color: \"\"\n  prefix: \"\"\n  suffix: G4\n  tone_ranges:\n  - F4-A#4\n"
                                     "- color: \"\"\n  prefix: \"\"\n  suffix: C4\n  tone_ranges:\n  - A#3-E4\n"
                                     "- color: \"\"\n  prefix: \"\"\n  suffix: G3\n  tone_ranges:\n  - C1-A3\n");
        }

        juce::String error;
        bank = Voicebank::load (folder, error);
    }

    ~TabiBank()  { folder.deleteRecursively(); }

    void write (const juce::String& path, const juce::String& text) const
    {
        const auto file = folder.getChildFile (path);
        file.getParentDirectory().createDirectory();
        file.replaceWithText (text, false, false, "\n");
    }

    static juce::String otoOf (const juce::String& pitch)
    {
        juce::String oto;

        for (const auto* alias : { "- a", "a", "eo", "ga", "geu", "geo", "gyeo", "na", "nyeo", "ha", "sa", "se", "yo", "ni", "da",
                                   "mi", "chi", "- n", "- h", "- hy", "- s", "- y", "a g", "eu g", "eo g", "a n", "a s", "a t", "a h",
                                   "a N", "a M", "eo NG", "N n", "M n", "M h", "NG h", "e y", "i d", "a R", "i R", "o R", "a -" })
            oto << "x.wav=" << alias << pitch << ",100,100,-300,60,20\n";

        return oto;
    }

    // The recordings themselves that sing these on one note, a phrase.
    Names recordings (const std::vector<const char*>& lyrics, int midi) const
    {
        std::vector<arpasing::SungNote> notes;

        for (size_t i = 0; i < lyrics.size(); ++i)
            notes.push_back ({ u8 (lyrics[i]), 500.0 * (double) i, 500.0, i > 0, midi });

        Names out;

        for (const auto& phones : utau::phonesFor (*bank, notes))
        {
            utau::NoteInput input;
            input.pitch = input.nextPitch = midi;
            input.phones = phones;
            const auto layout = utau::layoutNote (*bank, input);

            if (layout.main)
                out.push_back (layout.main->entry.alias);

            for (const auto& part : layout.more)
                out.push_back (part.entry.alias);
        }

        return out;
    }

    const juce::String breaths { "br1.wav=br,0,100,-300,0,0\nbr2.wav=br2,0,100,-300,0,0\ne.wav=a *,0,100,-300,0,0\n" };
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("carve-tabi-test", "", false);
    std::shared_ptr<const Voicebank> bank;
};

const juce::StringArray fourPitches { "G3", "C4", "G4", "B4" };
} // namespace

TEST_CASE ("Korean: a lyric's syllables, in Hangul either way it is encoded, or romanised", "[korean]")
{
    CHECK (korean::syllablesOf (u8 ("강")) == std::vector<korean::Syllable> { { 0, 0, 21 } });
    CHECK (korean::syllablesOf (u8 ("\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xbc")) == korean::syllablesOf (u8 ("강")));
    CHECK (korean::syllablesOf ("gang") == korean::syllablesOf (u8 ("강")));
    CHECK (korean::syllablesOf ("nyeo") == korean::syllablesOf (u8 ("녀")));
    CHECK (korean::syllablesOf (u8 ("사랑")).size() == 2);
    CHECK (korean::syllablesOf ({}) == korean::syllablesOf (u8 ("아")));
    CHECK (korean::syllablesOf ("br").empty());
    CHECK (korean::syllablesOf (u8 ("ㅋㅋ")).empty());
    CHECK (korean::syllablesOf (u8 ("か")).empty());
}

TEST_CASE ("Korean: syllables are sung as they are said", "[korean]")
{
    const std::pair<const char*, const char*> words[] = {
        { "음악", "으막" }, { "닭이", "달기" }, { "값이", "갑씨" }, { "있어", "이써" }, { "강아지", "강아지" },   // liaison
        { "좋다", "조타" }, { "많아", "마나" }, { "않는", "안는" }, { "축하", "추카" }, { "못해", "모태" },       // h
        { "좋아", "조아" }, { "전화", "전화" }, { "앉히다", "안치다" }, { "끓는", "끌른" },
        { "같이", "가치" }, { "굳이", "구지" }, { "닫히다", "다치다" },                                           // palatals
        { "학교", "학꾜" }, { "앉다", "안따" }, { "넓다", "널따" }, { "없다", "업따" }, { "국수", "국쑤" },       // tensing
        { "국물", "궁물" }, { "합니다", "함니다" }, { "독립", "동닙" }, { "정류", "정뉴" }, { "꽃말", "꼰말" },   // nasals
        { "신라", "실라" }, { "칼날", "칼랄" },                                                                   // laterals
        { "꽃", "꼳" }, { "부엌", "부억" }, { "앞", "압" }, { "삶", "삼" }, { "여덟", "여덜" },                   // last codas
    };

    for (const auto& [written, sounds] : words)
    {
        INFO (written);
        CHECK (said (written) == u8 (sounds));
    }
}

TEST_CASE ("Properties: pronouncing leaves the vowels, and one of seven codas", "[korean][properties]")
{
    REQUIRE (rc::check ("over any syllables", []
    {
        const auto count = *rc::gen::inRange<size_t> (1, 12);
        std::vector<korean::Syllable> written;

        for (size_t i = 0; i < count; ++i)
            written.push_back ({ *rc::gen::inRange (0, 19), *rc::gen::inRange (0, 21), *rc::gen::inRange (0, 28) });

        RC_ASSERT (korean::syllablesOf (korean::toHangul (written)) == written);

        const auto spoken = korean::pronounce (written);
        RC_ASSERT (spoken.size() == written.size());

        for (size_t i = 0; i < count; ++i)
        {
            const auto c = spoken[i].coda;
            RC_ASSERT (spoken[i].vowel == written[i].vowel);
            RC_ASSERT (spoken[i].onset >= 0 && spoken[i].onset < 19);
            RC_ASSERT (c == 0 || c == 1 || c == 4 || c == 7 || c == 8 || c == 16 || c == 17 || c == 21);
        }
    }));
}

TEST_CASE ("Korean: the recordings a phrase is sung from", "[korean][voicebank]")
{
    const KoreanBank korean;
    REQUIRE (korean.bank != nullptr);
    REQUIRE (korean.bank->isKoreanCvvc());

    CHECK (korean.sung ({ "가" }) == Names { "ga | a R" });
    CHECK (korean.sung ({ "가", "가" }) == Names { "ga | a g", "ga | a R" });
    CHECK (korean.sung ({ "가", "과" }) == Names { "ga | a gw", "gwa | a R" });      // the glide in the way in
    CHECK (korean.sung ({ "가", "까" }) == Names { "ga | a k", "kka | a R" });
    CHECK (korean.sung ({ "가", "차" }) == Names { "ga | a t", "cha | a R" });      // ch closes as t does
    CHECK (korean.sung ({ "아", "아" }) == Names { "- a", "a a | a R" });
    CHECK (korean.sung ({ "가", "야" }) == Names { "ga | a y", "ya | a R" });
    CHECK (korean.sung ({ "간", "가" }) == Names { "ga | a N | N g", "ga | a R" });
    CHECK (korean.sung ({ "각", "사" }) == Names { "ga | a K | K ss", "ssa | a R" });
    CHECK (korean.sung ({ "강", "아" }) == Names { "ga | a ng", "nga | a R" });
    CHECK (korean.sung ({ "강", "하" }) == Names { "ga | a NG | NG h", "ha | a R" });
    CHECK (korean.sung ({ "날", "라" }) == Names { "na | a L | L l", "la | a R" });
    CHECK (korean.sung ({ "각" }) == Names { "ga | a K" });                          // a stop is its own end
    CHECK (korean.sung ({ "간" }) == Names { "ga | a N | N R" });
    CHECK (korean.sung ({ "의" }) == Names { "- eu | eu i | i R" });
    CHECK (korean.sung ({ "같", "이" }) == Names { "ga | a t", "chi | i R" });
    CHECK (korean.sung ({ "간", "-", "가" }) == Names { "ga", "ga~ | a N | N g", "ga | a R" });   // the last note has the coda
    CHECK (korean.sung ({ "-" }) == Names { "" });
    CHECK (korean.sung ({ "가", "br", "가" }) == Names { "ga | a R", "br", "ga | a R" });

    CHECK (korean::sings (*korean.bank, u8 ("갑"), 60));
    CHECK (korean::sings (*korean.bank, "br", 60));
    CHECK_FALSE (korean::sings (*korean.bank, u8 ("뷁"), 60));
    CHECK_FALSE (korean::sings (*korean.bank, u8 ("か"), 60));
}

TEST_CASE ("Korean: a TABI bank of several pitches sings each note from its own", "[korean][voicebank]")
{
    const TabiBank tabi (fourPitches);
    REQUIRE (tabi.bank != nullptr);
    REQUIRE (tabi.bank->isKoreanCvvc());

    // Both sides of every edge, and past the ends of the ranges.
    const std::pair<int, const char*> notes[] = { { 0, "G3" }, { 24, "G3" }, { 55, "G3" }, { 57, "G3" }, { 58, "C4" },
                                                  { 64, "C4" }, { 65, "G4" }, { 70, "G4" }, { 71, "B4" }, { 107, "B4" },
                                                  { 127, "B4" } };

    for (const auto& [midi, pitch] : notes)
    {
        INFO (midi);
        const auto* entry = tabi.bank->lookupAt ("ga", midi);
        REQUIRE (entry != nullptr);
        CHECK (entry->alias == juce::String ("ga") + pitch);
        CHECK (entry->file.getParentDirectory().getFileName() == pitch);
    }

    // The breaths have no pitch, and are found from every one.
    for (const auto midi : { 50, 60, 67, 75 })
    {
        CHECK (tabi.recordings ({ "br" }, midi) == Names { "br" });
        CHECK (korean::sings (*tabi.bank, "br", midi));
    }

    REQUIRE (tabi.bank->getPreviewEntry() != nullptr);
    CHECK (tabi.bank->getPreviewEntry()->alias == "aC4");
}

TEST_CASE ("Korean: a TABI bank's pitches sing what one without them does", "[korean][voicebank]")
{
    const TabiBank many (fourPitches), one ({});
    REQUIRE (many.bank != nullptr);
    REQUIRE (one.bank != nullptr);
    REQUIRE (one.bank->isKoreanCvvc());

    const std::vector<const char*> phrases[] = { { "안", "녕", "하", "세", "요" }, { "감", "사", "합", "니", "다" }, { "같", "이" } };

    for (const auto& phrase : phrases)
        for (const auto& [midi, pitch] : { std::pair (52, "G3"), std::pair (60, "C4"), std::pair (67, "G4"), std::pair (72, "B4") })
        {
            auto expected = one.recordings (phrase, midi);
            CHECK (expected.size() > phrase.size());

            for (auto& alias : expected)
                alias << pitch;

            CHECK (many.recordings (phrase, midi) == expected);
        }

    CHECK (one.recordings ({ "안", "녕" }, 60) == Names { "- a", "a N", "N n", "nyeo", "eo NG" });
    CHECK (one.recordings ({ "같", "이" }, 60) == Names { "ga", "a t", "chi", "i R" });
}

TEST_CASE ("Korean: a phrase starts on the consonant alone where that is what a bank has", "[korean][voicebank]")
{
    const TabiBank tabi ({});
    REQUIRE (tabi.bank != nullptr);

    CHECK (tabi.recordings ({ "나" }, 60) == Names { "- n", "na", "a R" });
    CHECK (tabi.recordings ({ "녀" }, 60) == Names { "- n", "nyeo" });               // no "- ny": the plain one
    CHECK (tabi.recordings ({ "요" }, 60) == Names { "- y", "yo", "o R" });
    CHECK (tabi.recordings ({ "아" }, 60) == Names { "- a", "a R" });
    CHECK (tabi.recordings ({ "가" }, 60) == Names { "ga", "a R" });                 // no "- g"
    CHECK (tabi.recordings ({ "아", "나" }, 60) == Names { "- a", "a n", "na", "a R" });   // only at the start

    // Ahead of the note, whose start the syllable keeps.
    const auto phones = korean::phonesFor (*tabi.bank, { { u8 ("나"), 1000.0, 500.0, false, 60 } });
    REQUIRE (phones[0].phones.size() == 3);
    CHECK (phones[0].phones[0].anchorMs < 0.0);
    CHECK (juce::exactlyEqual (phones[0].phones[1].anchorMs, 0.0));

    // A bank with whole syllables from silence (말차식) sings those, whether
    // or not it has the consonants too, and one with neither starts as it did.
    for (const auto* consonants : { "", "x.wav=- n,0,100,-300,60,20\n" })
    {
        const TabiBank files ({});
        files.write ("oto.ini", juce::String ("x.wav=- na,0,100,-300,60,20\nx.wav=na,0,100,-300,60,20\nx.wav=ga,0,100,-300,60,20\n"
                                              "x.wav=geu,0,100,-300,60,20\nx.wav=geo,0,100,-300,60,20\n"
                                              "x.wav=eu g,0,100,-300,60,20\nx.wav=eo g,0,100,-300,60,20\n"
                                              "x.wav=a R,0,100,-300,60,20\n") + consonants);
        juce::String error;
        const auto whole = Voicebank::load (files.folder, error);
        REQUIRE (whole != nullptr);

        const auto starts = [&] (const char* lyric)
        {
            return korean::phonesFor (*whole, { { u8 (lyric), 0.0, 500.0, false, 60 } })[0].phones;
        };

        REQUIRE (starts ("나").size() == 2);
        CHECK (starts ("나")[0].alias == "- na");
        REQUIRE (starts ("가").size() == 2);
        CHECK (starts ("가")[0].alias == "ga");
    }
}

TEST_CASE ("Properties: Korean recordings run in time order within their notes", "[korean][voicebank][properties]")
{
    const KoreanBank korean;

    REQUIRE (rc::check ("over any phrase", [&]
    {
        const std::vector<const char*> pool { "가", "각", "간", "강", "날", "라", "아", "의", "야", "과", "까", "차", "하",
                                              "-", "br", "사가", "뷁", "" };
        std::vector<arpasing::SungNote> notes;
        double at = 0.0;

        for (size_t i = 0, count = *rc::gen::inRange<size_t> (1, 10); i < count; ++i)
        {
            const auto length = (double) *rc::gen::inRange (20, 1500);
            notes.push_back ({ u8 (*rc::gen::elementOf (pool)), at, length, i > 0 && *rc::gen::arbitrary<bool>() });
            at += length;
        }

        const auto phones = korean::phonesFor (*korean.bank, notes);
        RC_ASSERT (phones.size() == notes.size());

        for (size_t i = 0; i < notes.size(); ++i)
        {
            double last = -1.0;

            for (const auto& phone : phones[i].phones)
            {
                RC_ASSERT (korean.bank->find (phone.alias) != nullptr);
                RC_ASSERT (phone.anchorMs > last);
                RC_ASSERT (phone.anchorMs <= notes[i].lengthMs + 1.0e-6);
                last = phone.anchorMs;
            }

            utau::NoteInput input;
            input.lengthMs = notes[i].lengthMs;
            input.phones = phones[i];
            RC_ASSERT (utau::layoutNote (*korean.bank, input).main.has_value() == ! phones[i].phones.empty());
        }
    }));
}

TEST_CASE ("The Lyrics box cuts Korean a syllable a note", "[korean][lyrics]")
{
    using lyrics::Reading;
    const auto text = u8 ("안녕, 하- 세요 [사랑]\nbr gang");
    const Names notes { u8 ("안"), u8 ("녕"), u8 ("하"), "-", u8 ("세"), u8 ("요"), u8 ("사랑"), "br", "gang" };
    CHECK (lyrics::split (text, Reading::korean) == notes);
    CHECK (lyrics::split (u8 ("\xe1\x84\x80\xe1\x85\xa1\xe1\x86\xbc"), Reading::korean) == Names { u8 ("강") });

    std::vector<lyrics::Sung> sung;

    for (const auto& note : notes)
        sung.push_back ({ note, false });

    CHECK (lyrics::split (lyrics::join (sung, Reading::korean), Reading::korean) == notes);
    CHECK (lyrics::join ({ { {}, false } }, Reading::korean) == u8 ("아"));
}
