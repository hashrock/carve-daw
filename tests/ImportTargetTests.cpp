// A file read on a thread of its own is for the song that was open when the
// reading began (src/app/ImportTarget.h): what MainComponent asks before it
// puts a MIDI file or a UST where the user is by then.

#include <catch2/catch_test_macros.hpp>

#include "app/ImportTarget.h"
#include "app/UstOpenThread.h"

using namespace carve;

namespace
{
// A UST read as the app reads it, `meanwhile` done to the song before the
// result is looked at: how many tracks the song has once it has been.
int tracksAfterReading (model::Song& song, const std::function<void()>& meanwhile)
{
    const juce::TemporaryFile ust (".ust");
    ust.getFile().replaceWithText ("[#VERSION]\nUST Version1.2\n[#SETTING]\nTempo=120.00\n[#0000]\nLength=480\nLyric=a\nNoteNum=60\n[#TRACKEND]\n");

    const app::ImportTarget target (song);
    bool finished = false;
    app::UstOpenThread reading ({ ust.getFile() }, {}, [&] (const app::UstOpenThread::Outcome& outcome)
    {
        finished = true;
        REQUIRE (outcome.prepared);

        if (target.isStill (song))
            model::ustsong::commit (*outcome.prepared, song, {}, "Backing", nullptr);
    });

    meanwhile();

    for (int i = 0; i < 500 && ! finished; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    REQUIRE (finished);
    return song.getNumGenerators();
}
} // namespace

TEST_CASE ("A UST goes into the song it was opened for, and no other", "[ust-target]")
{
    auto song = model::Song::create ("First");
    CHECK (tracksAfterReading (song, [] {}) == 2);   // the part, and a place for its backing

    // Edited meanwhile, it is the same song.
    CHECK (tracksAfterReading (song, [&] { song.setTempo (90.0, nullptr); }) == 3);

    // Another one opened: it is left as it was.
    CHECK (tracksAfterReading (song, [&] { song = model::Song::create ("Second"); }) == 0);

    // So is the same file opened again, whose content is the same.
    CHECK (tracksAfterReading (song, [&] { song = model::Song (song.state.createCopy()); }) == 0);

    CHECK (! app::ImportTarget().isStill (song));
}
