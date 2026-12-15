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
