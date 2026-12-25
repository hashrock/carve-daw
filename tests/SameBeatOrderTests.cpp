// Events on one beat reach carve-core in the order the song holds them, on
// every OS. An instrument hears that order: Slate draws each note's random
// phases as it arrives, the drums a seed. Sorted with std::sort they came out
// as the standard library's algorithm left them, and past 16 events
// libstdc++ shuffled the chords: one sample song was up to 3.4 dB different
// on Linux.

#include <map>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "model/SongModel.h"
#include "sync/CoreSong.h"
#include "sync/ModelInstances.h"

namespace
{
using namespace carve::model;
namespace sync = carve::sync;

// More than 16 events, below which every library sorts by insertion.
constexpr int numChords = 24;
const std::vector<int> chord { 64, 40, 66, 52, 55 };
} // namespace

TEST_CASE ("A chord's notes are played in the order the pattern holds them", "[sync][same-beat]")
{
    auto song = Song::create ("Chords");
    auto generator = song.addGenerator ("Synth", Generator::synthType, nullptr);
    auto pattern = generator.addPattern ("Chords", numChords, nullptr);
    // The last chord first, so there is something to sort.
    for (int beat = numChords; --beat >= 0;)
        for (const auto pitch : chord)
            pattern.addNote (beat, 0.5, pitch, 100, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);

    sync::ModelInstances instances (song);
    juce::StringArray skipped;
    const auto made = sync::coreSongOf (song, 48000.0, {}, instances, skipped);
    REQUIRE (made.tracks.size() == 1);
    REQUIRE (made.tracks[0].clips.size() == 1);

    const auto& clip = made.tracks[0].clips[0];
    std::map<int, std::vector<int>> played;
    for (const auto& event : clip.midi)
        if (const auto* bytes = clip.bytes.data() + event.offset; event.size == 3 && (bytes[0] & 0xf0) == 0x90 && bytes[2] > 0)
            played[juce::roundToInt (event.beat)].push_back (bytes[1]);

    REQUIRE (played.size() == (size_t) numChords);
    for (const auto& [beat, pitches] : played)
    {
        INFO ("beat " << beat);
        CHECK (pitches == chord);
    }
}

TEST_CASE ("Automation points on one beat keep the order they were added in", "[sync][same-beat]")
{
    auto song = Song::create ("Steps");
    auto lane = song.addGenerator ("Synth", Generator::synthType, nullptr).addAutomationLane (AutomationLane::volumeTarget, {}, nullptr);
    // A step up on every beat: two points on it, the low one first.
    for (int beat = numChords; --beat >= 0;)
    {
        lane.addPoint (beat, 0.25f, nullptr);
        lane.addPoint (beat, 0.75f, nullptr);
    }

    const auto points = lane.getPoints();
    REQUIRE (points.size() == (size_t) numChords * 2);
    for (size_t i = 0; i < points.size(); ++i)
    {
        INFO ("point " << i);
        CHECK (points[i].getValue() == (i % 2 == 0 ? 0.25f : 0.75f));
    }
}
