// Where a loop turns round, in beats, on a song that is not at 120 BPM: the
// app's own transport bar over carve-core's playback, on a device played one
// block at a time. The bar's timer and the song's reload are separate
// messages, and either may come first; the loop is the same one both ways.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "ManualAudioDevice.h"
#include "PlaybackTransport.h"
#include "app/TransportBar.h"
#include "sync/CoreRender.h"
#include "sync/RenderFile.h"
#include "sync/TempoMap.h"

using namespace carve;

namespace
{
constexpr double rate = 44100.0;
constexpr int block = 512;

model::Song songAt (double bpm, double loopStart, double loopEnd)
{
    auto song = model::Song::create ("Test");
    song.setTempo (bpm, nullptr);
    auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    song.getPlaylist().addClip (synth, synth.addPattern ("A", 32.0, nullptr), 0.0, nullptr);
    if (loopEnd > loopStart)
        song.setLoopRange (loopStart, loopEnd, nullptr);
    return song;
}

struct App
{
    App()
    {
        REQUIRE (playback != nullptr);
        bar.getTransport().use (&engine);
        bar.setPatternMode (false);
        load();
        tick();
    }

    void load()
    {
        REQUIRE (playback->load (song, error));
        process();   // the device takes it
    }

    // The bar's timer, which hands over the loop. The message loop never runs
    // here, so it comes round only when told to.
    void tick()  { bar.update(); }

    void open (model::Song next, bool barFirst)
    {
        song = std::move (next);
        bar.setSong (song);
        inOrder (barFirst);
    }

    void inOrder (bool barFirst)
    {
        if (barFirst)
            tick();
        load();
        tick();
    }

    void process()
    {
        juce::AudioBuffer<float> audio (2, block);
        audio.clear();
        rig.process (audio);
    }

    // Plays from `from` until the playhead jumps back: where it was last,
    // and where it went, in beats.
    std::pair<double, double> turn (double from)
    {
        const sync::TempoMap tempo (song);
        playback->setPositionBeat (from);
        playback->play();
        process();
        auto last = playback->getPosition();
        for (int i = 0; i < (int) (60.0 * rate / block); ++i)
        {
            process();
            const auto now = playback->getPosition();
            if (now < last)
            {
                playback->stop();
                return { tempo.beatAt (last), tempo.beatAt (now) };
            }
            last = now;
        }
        playback->stop();
        return { -1.0, -1.0 };
    }

    double beatsPerBlock() const  { return block / rate * song.getTempo() / 60.0; }

    void checkTurns (double start, double end)
    {
        const auto [last, next] = turn (std::max (start, end - 6.0));
        INFO ("at " << song.getTempo() << " BPM the loop to beat " << end << " turned after " << last << ", to " << next);
        CHECK (last <= end + 1.0e-3);
        CHECK (last > end - 1.01 * beatsPerBlock());
        CHECK (next >= start - 1.0e-3);
        CHECK (next < start + 1.01 * beatsPerBlock());
    }

    test::ManualAudioDevices rig { rate, block };
    juce::String error;
    std::unique_ptr<sync::CorePlayback> playback = sync::CorePlayback::start (rig.getDeviceManager(), error);
    test::PlaybackTransport engine { *playback };
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Untitled");   // at 120, as the app starts
    app::TransportBar bar { song, undo };
};
} // namespace

TEST_CASE ("A song opened at another tempo loops where its range ends", "[loop-tempo]")
{
    for (const bool barFirst : { false, true })
        for (const double bpm : { 60.0, 120.0, 141.0, 174.5 })
        {
            INFO ((barFirst ? "the bar's timer before the reload" : "the reload before the bar's timer"));
            App a;
            a.open (songAt (bpm, 0.0, 32.0), barFirst);
            a.checkTurns (0.0, 32.0);
            a.open (songAt (97.0, 8.0, 24.0), barFirst);
            a.checkTurns (8.0, 24.0);
        }
}

TEST_CASE ("Play pressed before the bar's timer has come round loops as the song asks", "[loop-tempo]")
{
    App a;
    a.open (songAt (120.0, 0.0, 0.0), false);
    REQUIRE (! a.bar.getTransport().isLooping());

    // A song with a loop, and one without, each played as soon as it is here.
    for (const bool hasLoop : { true, false })
    {
        a.song = songAt (97.0, 8.0, hasLoop ? 24.0 : 0.0);
        a.bar.setSong (a.song);
        a.load();
        a.bar.togglePlay();
        CHECK (a.bar.getTransport().isLooping() == hasLoop);
        a.bar.togglePlay();
        a.process();
    }
}

TEST_CASE ("A song with no range loops at its own end, at any tempo", "[loop-tempo]")
{
    for (const bool barFirst : { false, true })
    {
        INFO ((barFirst ? "the bar's timer before the reload" : "the reload before the bar's timer"));
        App a;
        a.open (songAt (90.0, 0.0, 8.0), false);
        a.open (songAt (141.0, 0.0, 0.0), barFirst);

        // LOOP ticked by hand: the whole song, 32 beats of it.
        for (auto* child : a.bar.getTransportStrip().getChildren())
            if (auto* box = dynamic_cast<juce::ToggleButton*> (child))
                if (! box->getToggleState())
                    box->setToggleState (true, juce::sendNotificationSync);

        REQUIRE (a.bar.getTransport().isLooping());
        a.checkTurns (0.0, 32.0);

        a.song.setTempo (75.0, nullptr);
        a.inOrder (barFirst);
        a.checkTurns (0.0, 32.0);
    }
}

TEST_CASE ("A tempo change part-way moves the loop's end with it", "[loop-tempo]")
{
    for (const bool barFirst : { false, true })
    {
        INFO ((barFirst ? "the bar's timer before the reload" : "the reload before the bar's timer"));
        App a;
        auto song = songAt (141.0, 8.0, 32.0);
        song.addTempoChange (16.0, 70.0, nullptr);
        a.open (song, barFirst);
        a.checkTurns (8.0, 32.0);
    }
}

TEST_CASE ("An export of the loop is as long as its beats", "[loop-tempo]")
{
    for (const double bpm : { 120.0, 141.0 })
    {
        const auto loop = sync::getGameLoop (songAt (bpm, 8.0, 32.0), rate);
        REQUIRE (loop);
        CHECK (std::abs ((double) loop->loopStart - 8.0 * 60.0 / bpm * rate) <= 1.0);
        CHECK (std::abs ((double) loop->loopLength - 24.0 * 60.0 / bpm * rate) <= 1.0);
    }
}

TEST_CASE ("A tempo edited keeps the loop on its beats", "[loop-tempo]")
{
    for (const bool barFirst : { false, true })
    {
        INFO ((barFirst ? "the bar's timer before the reload" : "the reload before the bar's timer"));
        App a;
        a.open (songAt (120.0, 4.0, 16.0), false);

        // Over and over, as a drag on the tempo is.
        for (const double bpm : { 141.0, 90.5, 200.0, 133.3 })
        {
            a.song.setTempo (bpm, nullptr);
            a.inOrder (barFirst);
            a.checkTurns (4.0, 16.0);
        }
    }
}

TEST_CASE ("A seek lands on its beat, whatever song the engine has yet", "[loop-tempo]")
{
    App a;
    auto& transport = a.bar.getTransport();
    a.open (songAt (120.0, 0.0, 0.0), false);

    const auto isAt = [&] (double beat)
    {
        INFO ("asked for beat " << beat << ", is on " << transport.getPositionBeat());
        CHECK (std::abs (transport.getPositionBeat() - beat) < 1.0e-3);
        CHECK (std::abs (a.playback->getPosition() - sync::TempoMap (a.song).secondsAt (beat)) < 1.0e-3);
    };

    // Between a tempo edited and its reload, stopped and playing.
    a.song.setTempo (60.0, nullptr);
    transport.setPositionBeat (8.0);
    CHECK (transport.getPositionBeat() == 8.0);
    a.load();
    isAt (8.0);

    transport.play();
    a.song.setTempo (141.0, nullptr);
    transport.setPositionBeat (12.0);
    a.load();
    CHECK (std::abs (transport.getPositionBeat() - 12.0) <= 1.01 * a.beatsPerBlock());
    transport.stop();
    a.process();

    // And while an export has the playback off the device: the reload waits
    // for its end, however long the tempo and the playhead are played with.
    a.playback->setSuspended (true);
    a.song.setTempo (90.0, nullptr);
    transport.setPositionBeat (4.0);
    CHECK (transport.getPositionBeat() == 4.0);
    a.song.addTempoChange (8.0, 180.0, nullptr);
    transport.setPositionBeat (16.0);
    CHECK (transport.getPositionBeat() == 16.0);
    a.playback->setSuspended (false);
    a.load();
    isAt (16.0);

    // Playing on from there.
    transport.play();
    a.process();
    CHECK (transport.getPositionBeat() > 16.0);
    CHECK (transport.getPositionBeat() < 16.1);
}
