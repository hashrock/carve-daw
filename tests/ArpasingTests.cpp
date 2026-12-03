#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "TestDictionary.h"
#include "voice/Arpasing.h"
#include "voice/UtauLayout.h"
#include "voice/VocalScore.h"
#include "voice/Voicebank.h"

using namespace carve::voice;
using Catch::Matchers::WithinAbs;

namespace
{
using carve::tests::useTestDictionary;

juce::StringArray describe (const arpasing::NotePhones& note)
{
    juce::StringArray out;

    for (const auto& p : note.phones)
        out.add (p.previous + " " + p.symbol + " @" + juce::String (juce::roundToInt (p.anchorMs))
                 + (p.holds ? " held" : ""));

    return out;
}

arpasing::SungNote note (const char* lyric, double startMs, double lengthMs, bool followsOn)
{
    return { lyric, startMs, lengthMs, followsOn };
}
} // namespace

TEST_CASE ("ARPAsing: a lyric's symbols, from the dictionary or written out", "[arpasing]")
{
    useTestDictionary();

    CHECK (arpasing::symbolsOf ("hello") == juce::StringArray { "hh", "ah", "l", "ow" });
    CHECK (arpasing::symbolsOf ("Hello,") == juce::StringArray { "hh", "ah", "l", "ow" });
    CHECK (arpasing::symbolsOf ("[r iy1 d]") == juce::StringArray { "r", "iy", "d" });
    CHECK (arpasing::symbolsOf ("hh.ah0.l.ow1") == juce::StringArray { "hh", "ah", "l", "ow" });
    CHECK (arpasing::symbolsOf ("[hello]") == juce::StringArray { "hh", "ah", "l", "ow" });
    CHECK (arpasing::symbolsOf ("nonsenseword").isEmpty());
    CHECK (arpasing::symbolsOf ("+").isEmpty());
    CHECK (arpasing::isExtender ("+"));
    CHECK (arpasing::isExtender ("+~"));
}

TEST_CASE ("ARPAsing: a word alone, its consonants ahead and the end into silence", "[arpasing]")
{
    useTestDictionary();

    const auto phones = arpasing::phonesFor ({ note ("ball", 1000.0, 500.0, false) });
    REQUIRE (phones.size() == 1);

    // b a step before the note, the vowel on it, l half way through what is
    // left at most, the silence at the note's end.
    CHECK (describe (phones[0]) == juce::StringArray { "- b @-60", "b ao @0", "ao l @440", "l - @500" });
    CHECK (! phones[0].before);
    CHECK (! phones[0].after);
}

TEST_CASE ("ARPAsing: a word over its + notes, a syllable each", "[arpasing]")
{
    useTestDictionary();

    const auto phones = arpasing::phonesFor ({ note ("hello", 0.0, 400.0, false), note ("+", 400.0, 400.0, true),
                                               note ("+~", 800.0, 400.0, true) });
    REQUIRE (phones.size() == 3);

    CHECK (describe (phones[0]) == juce::StringArray { "- hh @-60", "hh ah @0" });
    CHECK (describe (phones[1]) == juce::StringArray { "ah l @-60", "l ow @0" });
    CHECK (describe (phones[2]) == juce::StringArray { "l ow @0 held", "ow - @400" });

    // Each note knows the recordings either side of its own.
    REQUIRE (phones[0].after);
    CHECK (phones[0].after->symbol == "l");
    CHECK_THAT (phones[0].after->anchorMs, WithinAbs (340.0, 1.0e-9));
    REQUIRE (phones[1].before);
    CHECK (phones[1].before->symbol == "ah");
    CHECK_THAT (phones[1].before->anchorMs, WithinAbs (-400.0, 1.0e-9));
}

TEST_CASE ("ARPAsing: words that run on share the consonants between them", "[arpasing]")
{
    useTestDictionary();

    // ball game: l and g between the two vowels, a step each before game's;
    // on a short note, no more than half the time between the vowels.
    auto phones = arpasing::phonesFor ({ note ("ball", 0.0, 500.0, false), note ("game", 500.0, 500.0, true) });
    CHECK (describe (phones[0]) == juce::StringArray { "- b @-60", "b ao @0", "ao l @380" });
    CHECK (describe (phones[1]) == juce::StringArray { "l g @-60", "g ey @0", "ey m @440", "m - @500" });

    phones = arpasing::phonesFor ({ note ("ball", 0.0, 100.0, false), note ("game", 100.0, 500.0, true) });
    CHECK (describe (phones[0]) == juce::StringArray { "- b @-60", "b ao @0", "ao l @50" });
    CHECK (describe (phones[1]) == juce::StringArray { "l g @-25", "g ey @0", "ey m @440", "m - @500" });

    // A rest between them: two phrases, each ending and starting on silence.
    phones = arpasing::phonesFor ({ note ("ball", 0.0, 400.0, false), note ("game", 500.0, 500.0, false) });
    CHECK (describe (phones[0]).joinIntoString (",").endsWith ("l - @400"));
    CHECK (describe (phones[1])[0] == "- g @-60");
    CHECK (! phones[0].after);
    CHECK (! phones[1].before);

    // A word the dictionary lacks sings nothing, and breaks the phrase.
    phones = arpasing::phonesFor ({ note ("ball", 0.0, 500.0, false), note ("zzyzx", 500.0, 500.0, true),
                                    note ("game", 1000.0, 500.0, true) });
    CHECK (phones[1].phones.empty());
    CHECK (describe (phones[0]).joinIntoString (",").endsWith ("l - @500"));
    CHECK (describe (phones[2])[0] == "- g @-60");
}

TEST_CASE ("ARPAsing: a bank's diphones placed around a note", "[arpasing]")
{
    useTestDictionary();

    struct Bank
    {
        Bank()
        {
            folder.createDirectory();
            // offset, consonant, cutoff, preutterance, overlap
            folder.getChildFile ("oto.ini").replaceWithText ("1.wav=- b,0,80,-300,50,10\n"
                                                             "2.wav=b ao,0,100,-400,60,20\n"
                                                             "3.wav=ao l,0,90,-300,70,30\n"
                                                             "4.wav=l -,0,120,-300,40,20\n",
                                                             false, false, "\n");
            folder.getChildFile ("character.yaml")
                .replaceWithText ("default_phonemizer: OpenUtau.Plugin.Builtin.ArpasingPhonemizer\n");
        }

        ~Bank()  { folder.deleteRecursively(); }

        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getNonexistentChildFile ("carve-arpasing-test", "", false);
    } files;

    juce::String error;
    const auto bank = Voicebank::load (files.folder, error);
    REQUIRE (bank != nullptr);
    CHECK (bank->isArpasing());
    CHECK (bank->resolveDiphone ("ow", "l", 60)->alias == "ao l");   // a vowel close by stands in
    CHECK (bank->resolveDiphone ("-", "ao", 60) == nullptr);

    utau::NoteInput input;
    input.pitch = 60;
    input.lengthMs = 500.0;
    input.phones = arpasing::phonesFor ({ note ("ball", 0.0, 500.0, false) })[0];

    const auto layout = utau::layoutNote (*bank, input);
    REQUIRE (layout.main);
    REQUIRE (layout.more.size() == 3);

    const auto& b = *layout.main;
    const auto& ao = layout.more[0];
    const auto& l = layout.more[1];
    const auto& end = layout.more[2];

    CHECK (b.entry.alias == "- b");
    CHECK_THAT (b.anchorMs, WithinAbs (-60.0, 1.0e-9));
    CHECK_THAT (b.startMs(), WithinAbs (-110.0, 1.0e-9));

    // "b ao" on the note's start, its 60 ms preutterance cut to the 60 ms
    // it has after "- b" by UTAU's rule (at most half of it: 30 ms).
    CHECK_THAT (ao.anchorMs, WithinAbs (0.0, 1.0e-9));
    CHECK (ao.preutterMs - ao.overlapMs <= 30.0 + 1.0e-9);

    // Each ends under the head of the next.
    CHECK_THAT (b.endMs, WithinAbs (ao.startMs() + ao.overlapMs, 1.0e-9));
    CHECK_THAT (ao.endMs, WithinAbs (l.startMs() + l.overlapMs, 1.0e-9));
    CHECK_THAT (l.endMs, WithinAbs (end.startMs() + end.overlapMs, 1.0e-9));

    // The last into silence at the note's end, through its fixed part.
    CHECK (end.entry.alias == "l -");
    CHECK_THAT (end.anchorMs, WithinAbs (500.0, 1.0e-9));
    CHECK (end.endMs >= 500.0 + arpasing::consonantMs);
}

TEST_CASE ("ARPAsing: a step stops where the step out of its sound starts", "[arpasing]")
{
    struct Bank
    {
        Bank()
        {
            folder.createDirectory();
            // One recording of "- y uw d": "y uw"'s cutoff runs on past
            // where "uw d" starts to cross into the d.
            folder.getChildFile ("oto.ini").replaceWithText ("1.wav=- yA3,0,60,-200,50,0\n"
                                                             "1.wav=y uwA3,100,80,-700,60,20\n"
                                                             "1.wav=uw dA3,400,90,-300,70,30\n"
                                                             "1.wav=uw3A3,300,40,-500,20,20\n",
                                                             false, false, "\n");
            folder.getChildFile ("prefix.map").replaceWithText ("C4\t\tA3\n");
            folder.getChildFile ("character.yaml")
                .replaceWithText ("default_phonemizer: OpenUtau.Plugin.Builtin.ArpasingPhonemizer\n");
        }

        ~Bank()  { folder.deleteRecursively(); }

        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getNonexistentChildFile ("carve-arpasing-test", "", false);
    } files;

    juce::String error;
    const auto bank = Voicebank::load (files.folder, error);
    REQUIRE (bank != nullptr);

    // At "uw d"'s start and overlap; a held "uw" (no step out) is no limit.
    CHECK_THAT (bank->find ("y uwA3")->endLimitMs, WithinAbs (430.0, 1.0e-9));
    CHECK_THAT (bank->find ("- yA3")->endLimitMs, WithinAbs (120.0, 1.0e-9));  // its y gives way to "y uw"
    CHECK_THAT (bank->find ("uw dA3")->endLimitMs, WithinAbs (0.0, 1.0e-9));
}
