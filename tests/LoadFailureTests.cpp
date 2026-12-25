// A song carve-core refuses: which song plays then, who is told, and that
// loading again once the cause is gone puts it right. And an audio clip whose
// file cannot play, which is not that: only its track is left out.

#include <catch2/catch_test_macros.hpp>

#include "ManualAudioDevice.h"
#include "MessagePump.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"

using namespace carve;

namespace
{
constexpr double rate = 48000.0;
constexpr int block = 512;

model::Song songAt (double bpm)
{
    auto song = model::Song::create ("Test");
    song.setTempo (bpm, nullptr);
    auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    auto pattern = synth.addPattern ("A", 32.0, nullptr);
    pattern.addNote (0.0, 32.0, 60, 100, nullptr);
    song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);
    return song;
}

struct Rig
{
    Rig()
    {
        REQUIRE (playback != nullptr);
        playback->onLoaded = [this] { told.add (playback->getLoadError()); };
    }

    // What plays from beside the song, as MainComponent keeps it.
    void open (const model::Song& song)
    {
        live.reset();
        live = std::make_unique<sync::LiveSync> (song);
        live->setSampleRate (rate);
        live->flush();
    }

    bool load (const model::Song& song)
    {
        live->flush();
        return playback->load (song, error);
    }

    // Takes the song out of carve-core's reach -- two generators with one
    // id, which no edit makes; `mend` puts it back.
    void breakSong (model::Song& song)
    {
        const auto generator = song.getGenerators().front().state;
        twin = generator.createCopy();
        generator.getParent().appendChild (twin, nullptr);
    }

    void mend()  { twin.getParent().removeChild (twin, nullptr); }

    // The loudest sample of ten blocks.
    float render()
    {
        float peak = 0.0f;
        juce::AudioBuffer<float> audio (2, block);
        for (int i = 0; i < 10; ++i)
        {
            audio.clear();
            devices.process (audio);
            peak = std::max (peak, audio.getMagnitude (0, block));
        }
        return peak;
    }

    test::ManualAudioDevices devices { rate, block };
    juce::ValueTree twin;
    juce::String error;
    juce::StringArray told;
    std::unique_ptr<sync::LiveSync> live;
    std::unique_ptr<sync::CorePlayback> playback = sync::CorePlayback::start (devices.getDeviceManager(), error);
};
} // namespace

TEST_CASE ("An edit carve-core refuses leaves the version before it playing, and says so", "[load-failure]")
{
    Rig rig;
    auto song = songAt (120.0);
    rig.open (song);
    REQUIRE (rig.load (song));
    CHECK (rig.playback->getLoadError().isEmpty());
    rig.playback->play();
    CHECK (rig.render() > 0.001f);

    rig.breakSong (song);
    CHECK_FALSE (rig.load (song));
    CHECK (rig.playback->getLoadError().isNotEmpty());
    CHECK (rig.playback->getLoadError() == rig.error);
    CHECK (rig.playback->hasSong());
    CHECK (rig.playback->isPlaying());
    CHECK (rig.render() > 0.001f);

    rig.mend();
    CHECK (rig.load (song));
    CHECK (rig.playback->getLoadError().isEmpty());
    REQUIRE (rig.told.size() == 3);
    CHECK (rig.told[0].isEmpty());
    CHECK (rig.told[1].isNotEmpty());
    CHECK (rig.told[2].isEmpty());
}

TEST_CASE ("A document carve-core refuses does not leave the one before it playing", "[load-failure]")
{
    Rig rig;
    const auto first = songAt (120.0);
    rig.open (first);
    REQUIRE (rig.load (first));
    rig.playback->play();
    CHECK (rig.render() > 0.001f);

    // MainComponent::loadSong.
    rig.playback->stop();
    rig.playback->startOver();
    rig.playback->setPositionBeat (0.0);
    auto next = songAt (90.0);
    rig.breakSong (next);
    rig.open (next);
    CHECK_FALSE (rig.load (next));
    CHECK_FALSE (rig.playback->hasSong());
    rig.render();
    rig.playback->play();
    CHECK (rig.render() == 0.0f);
    rig.playback->stop();

    // An edit that does not help changes nothing; one that does plays it,
    // from its start.
    CHECK_FALSE (rig.load (next));
    CHECK_FALSE (rig.playback->hasSong());
    rig.mend();
    rig.playback->setPositionBeat (0.0);
    REQUIRE (rig.load (next));
    CHECK (rig.playback->hasSong());
    CHECK (rig.playback->getPositionBeat() == 0.0);
    rig.playback->play();
    CHECK (rig.render() > 0.001f);
}

TEST_CASE ("A song refused at a new device rate stops, and plays from its place once taken", "[load-failure]")
{
    Rig rig;
    auto song = songAt (120.0);
    rig.open (song);
    REQUIRE (rig.load (song));
    rig.playback->setPositionBeat (4.0);
    rig.playback->play();
    rig.render();
    rig.breakSong (song);

    const auto before = rig.playback->getPositionBeat();
    REQUIRE (before >= 4.0);
    rig.told.clear();
    rig.devices.setRate (44100.0);
    test::deliverMessages();
    REQUIRE (rig.told.size() == 1);
    CHECK (rig.told[0].isNotEmpty());
    CHECK_FALSE (rig.playback->hasSong());
    CHECK_FALSE (rig.playback->isPlaying());
    CHECK (rig.render() == 0.0f);
    CHECK (std::abs (rig.playback->getPositionBeat() - before) < 1.0e-3);

    rig.mend();
    REQUIRE (rig.load (song));
    CHECK (std::abs (rig.playback->getPositionBeat() - before) < 1.0e-3);
    rig.playback->play();
    CHECK (rig.render() > 0.001f);
}

namespace
{
// A song with an audio clip of `file` beside its synth, played.
struct WithClip
{
    explicit WithClip (const juce::File& file)
    {
        auto audio = song.addGenerator ("Audio", model::Generator::audioType, nullptr);
        song.getPlaylist().addAudioClip (audio, file, 0.0, 1.0, nullptr);
        rig.open (song);
        REQUIRE (rig.load (song));
        rig.playback->play();
    }

    Rig rig;
    model::Song song = songAt (120.0);
};
}

TEST_CASE ("A .wav that is not one leaves its track out, not the song", "[load-failure]")
{
    juce::TemporaryFile file (".wav");
    REQUIRE (file.getFile().replaceWithText ("not a wav file at all"));
    WithClip playing (file.getFile());

    CHECK (playing.rig.playback->getLoadError().isEmpty());
    REQUIRE (playing.rig.playback->getSkipped().size() == 1);
    CHECK (playing.rig.playback->getSkipped()[0].startsWith ("Audio: "));
    CHECK (playing.rig.render() > 0.001f);

    for (auto generator : playing.song.getGenerators())
        if (generator.isAudio())
            generator.setMuted (true, nullptr);
    REQUIRE (playing.rig.load (playing.song));
    CHECK (playing.rig.playback->getSkipped().isEmpty());   // not missed
}

TEST_CASE ("A WAV of a kind carve-core does not read is decoded for it", "[load-failure]")
{
    // 8-bit, a square wave: heard with the synth muted.
    juce::TemporaryFile file (".wav");
    juce::MemoryOutputStream out;
    const int frames = 48000;
    out.write ("RIFF", 4);
    out.writeInt (36 + frames);
    out.write ("WAVEfmt ", 8);
    out.writeInt (16);
    out.writeShort (1);
    out.writeShort (1);
    out.writeInt (48000);
    out.writeInt (48000);
    out.writeShort (1);
    out.writeShort (8);
    out.write ("data", 4);
    out.writeInt (frames);
    for (int i = 0; i < frames; ++i)
        out.writeByte ((char) ((i / 50) % 2 == 0 ? 192 : 64));
    REQUIRE (file.getFile().replaceWithData (out.getData(), out.getDataSize()));

    WithClip playing (file.getFile());
    CHECK (playing.rig.playback->getSkipped().isEmpty());
    playing.song.getGenerators().front().setMuted (true, nullptr);
    REQUIRE (playing.rig.load (playing.song));
    CHECK (playing.rig.render() > 0.1f);
}
