// spec/transport.qnt's traces of the position, the loop and the tempo
// (tests/traces/transport-app/, written by scripts/quint-traces.py) replayed
// through the app's own Transport and CorePlayback, over carve-core on a
// device played block by block. carve-core's own replay of the spec
// (carve-core/src/player/trace_tests.rs) is handed seconds; here they are
// made, from beats, at the tempo of one song or another: the half of the
// path a loop went wrong in (1cc2c9fb).
//
// A beat of the spec's at its tempo 1 is a quarter of a second. A seek goes
// out in the seconds the spec says: it has CorePlayback's song make them,
// where the app has its own do it (SEEK_IN_SECONDS in the spec, not fixed).

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "ManualAudioDevice.h"
#include "PlaybackTransport.h"

using namespace carve;

namespace
{
constexpr double rate = 48000.0;
constexpr int block = 600;
constexpr double secondsPerBeat = 0.25;   // at the spec's tempo 1
constexpr int blocksPerBeat = 20;         // the same
constexpr double songEnd = 5.0;           // the spec's END, where its position stays

// ITF writes an int as {"#bigint": "..."}.
int itfInt (const juce::var& v)  { return v.getProperty ("#bigint", v).toString().getIntValue(); }

model::Song songAt (int tempo)
{
    auto song = model::Song::create ("Trace");
    song.setTempo (60.0 / (secondsPerBeat * tempo), nullptr);
    auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    song.getPlaylist().addClip (synth, synth.addPattern ("A", 4.0, nullptr), 0.0, nullptr);

    // The limiter a new song has delays the sound, and the position with it;
    // the spec has no latency.
    auto master = song.getMasterBus().getEffectChain();
    for (const auto& effect : master.getEffects())
        master.removeEffect (effect, nullptr);
    return song;
}

struct Replay
{
    explicit Replay (int tempo)
    {
        REQUIRE (playback != nullptr);
        transport.use (&engine);
        load (tempo);
    }

    void load (int tempo)
    {
        REQUIRE (playback->load (songAt (tempo), error));
    }

    void seek (const juce::var& state)  { transport.setPosition (secondsPerBeat * itfInt (state["lastSent"]["arg"])); }

    void loop (const juce::var& state)
    {
        const auto& range = *state["uiLoop"]["#tup"].getArray();
        const int start = itfInt (range[0]), end = itfInt (range[1]);

        if (start >= 0)
            transport.setLoopRange ({ (double) start, (double) end });
        transport.setLooping (start >= 0);
    }

    // `beats` of the song playing, however many blocks its tempo makes them.
    void render (int beats, int tempo)
    {
        juce::AudioBuffer<float> audio (2, block);
        for (int i = 0; i < beats * tempo * blocksPerBeat; ++i)
        {
            audio.clear();
            rig.process (audio);
            // The views ask all the time. It is how CorePlayback learns that
            // a position set has been taken: from the first that differs.
            transport.getPosition();
        }
    }

    test::ManualAudioDevices rig { rate, block };
    juce::String error;
    std::unique_ptr<sync::CorePlayback> playback = sync::CorePlayback::start (rig.getDeviceManager(), error);
    test::PlaybackTransport engine { *playback };
    app::Transport transport;
};

void replay (const juce::Array<juce::var>& states)
{
    Replay r (itfInt (states[0]["tempo"]));

    for (int i = 1; i < states.size(); ++i)
    {
        const auto& state = states[i];
        const auto action = state["lastAction"].toString();
        INFO ("step " << i << " (" << action << ")");
        const int playerTempo = itfInt (state["playerTempo"]);

        if (action == "play")
            r.transport.play();
        else if (action == "stop")
            r.transport.stop();
        else if (action == "seek")
            r.seek (state);
        else if (action == "loop")
            r.loop (state);
        else if (action == "load")
            r.load (itfInt (state["tempo"]));
        else if (action == "openDocument")   // MainComponent::loadSong
        {
            r.transport.stop();
            r.playback->startOver();
            r.transport.setPosition (0.0);
        }
        else if (action == "render1" || action == "render2")
        {
            r.render (action == "render1" ? 1 : 2, playerTempo);
            const auto beat = std::min (songEnd, r.transport.getPosition() / (secondsPerBeat * playerTempo));
            CHECK (r.transport.isPlaying() == (bool) state["playing"]);
            // Within a sample; a loop on the wrong beats is out by a beat.
            CHECK (std::abs (beat - itfInt (state["pos"])) < 1.0e-3);
        }
        else
            REQUIRE (action == "setTempo");   // waits for its load
    }
}
} // namespace

TEST_CASE ("Quint traces of the transport replay through the app's own playback", "[quint][loop-tempo]")
{
    const auto files = juce::File (CARVE_TRACES_DIR).getChildFile ("transport-app").findChildFiles (juce::File::findFiles, false, "*.itf.json");
    REQUIRE (! files.isEmpty());

    for (const auto& file : files)
    {
        INFO (file.getFileName());
        const auto trace = juce::JSON::parse (file);
        REQUIRE (trace["states"].getArray() != nullptr);
        replay (*trace["states"].getArray());
    }
}
