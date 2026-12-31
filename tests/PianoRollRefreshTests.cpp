// What an open piano roll does when its pattern changes many times in one go,
// as a UST import changes it: once for every note and every point of the
// pitch it draws.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "app/PianoRollComponent.h"
#include "model/Singing.h"
#include "model/UstImport.h"
#include "plugins/VocalModelKernel.h"

using namespace carve;

namespace
{
// `numNotes` notes, each with a pitch line of its own (PBS/PBW/PBY), so the
// import draws far more points than there are notes.
juce::String ustWithPitch (int numNotes)
{
    const auto a = juce::String (juce::CharPointer_UTF8 ("\xe3\x81\x82"));   // あ
    juce::String text = "[#VERSION]\nUST Version1.2\n[#SETTING]\nTempo=120.00\n";

    for (int i = 0; i < numNotes; ++i)
        text << "[#" << juce::String (i).paddedLeft ('0', 4) << "]\n"
             << "Length=480\nLyric=" << a << "\nNoteNum=" << (60 + i % 5) << "\n"
             << "PBS=-40;0\nPBW=40,120,200\nPBY=-10,5,0\n";

    return text + "[#TRACKEND]\n";
}
} // namespace

TEST_CASE ("A UST import tells an open piano roll once, not once for each point", "[ust]")
{
    juce::UndoManager um;
    auto song = model::Song::create ("Ust");
    auto singer = song.addGenerator ("V", model::Generator::utauType, &um);
    auto pattern = singer.createPattern (&um, 4.0);

    app::PianoRollComponent roll (um);
    roll.setPattern (pattern);

    // What the window behind it hangs off this: the lyrics bar, which reads
    // every note's lyric each time it is told.
    int told = 0;
    roll.onNotesChanged = [&told] { ++told; };

    const auto imported = voice::ust::parse (ustWithPitch (200));
    REQUIRE (imported);

    voice::ust::ApplyOptions options;
    options.songMsPerBeat = 500.0;
    um.beginNewTransaction();
    voice::ust::applyToPattern (*imported, pattern, options, &um);

    // Thousands of changes to the pattern...
    REQUIRE (pattern.getControllerPoints (model::Pattern::Controller::singPitch).size() > 2000);

    // ...and the roll says so once, when the import is done.
    CHECK (told == 0);
    test::deliverMessages();
    CHECK (told == 1);
}

// The line the roll draws for the modelled singer reads its knobs from the
// song (singing::lineVoiceOf), a layer below the ones that declare them.
TEST_CASE ("The modelled singer's line reads the knobs its instrument has", "[singing]")
{
    using K = plugins::VocalModelKernel;
    auto song = model::Song::create ("Knobs");
    auto singer = song.addGenerator ("V", model::Generator::vocalModelType, nullptr);
    const auto& strength = K::parameters[K::strength];
    const auto& speed = K::parameters[K::speed];

    auto read = [&] { return *model::singing::lineVoiceOf (singer)->modelled; };
    CHECK ((float) read().strength == strength.defaultValue);
    CHECK ((float) read().speed == speed.defaultValue);

    for (const auto beyond : { -100.0f, 100.0f })
    {
        juce::ValueTree knobs (model::ids::PLUGIN);
        knobs.setProperty (model::ids::type, K::info.xmlTypeName, nullptr);
        knobs.setProperty (strength.property, beyond, nullptr);
        knobs.setProperty (speed.property, beyond, nullptr);
        singer.setInternalState (knobs, nullptr);
        CHECK ((float) read().strength == (beyond < 0.0f ? strength.start : strength.end));
        CHECK ((float) read().speed == (beyond < 0.0f ? speed.start : speed.end));
    }
}
