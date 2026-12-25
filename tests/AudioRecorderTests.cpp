// A take goes back where it was played: the song heard through one device,
// what is heard caught by another, each with its own delays and block size,
// and the take put on the playlist by what the devices say. Played on its own
// it lands on the song it was a recording of.

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "ManualAudioDevice.h"
#include "sync/AudioRecorder.h"
#include "sync/CoreRender.h"
#include "sync/TempoMap.h"

using namespace carve;

namespace
{
constexpr double rate = 48000.0;

struct Delays
{
    int outBlock = 512, inBlock = 512;
    // In samples: from a block's stamp to the air, and back from the air to
    // the stamp; and how far ahead of its stamp a block is asked for.
    int outLatency = 0, inLatency = 0, outAhead = 600;
    int jitterNs = 0;
};

// A song with something to line up on: notes of every length, nowhere even.
model::Song tune (double bpm, bool late)
{
    auto song = model::Song::create ("Tune");
    song.setTempo (bpm, nullptr);
    auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    auto pattern = synth.addPattern ("A", 32.0, nullptr);
    juce::Random r (7);
    for (double beat = 0.0; beat < 30.0; beat += 0.2 + 0.7 * r.nextDouble())
        pattern.addNote (beat, 0.1 + 0.4 * r.nextDouble(), 48 + r.nextInt (30), 60 + r.nextInt (60), nullptr);
    song.getPlaylist().addClip (synth, pattern, 0.0, nullptr);
    // An effect that looks ahead: the song is heard that much behind.
    if (late)
        synth.getEffectChain().addEffect ("carveLimiter", nullptr, nullptr);
    return song;
}

struct Rig
{
    Rig (Delays d, bool oneDevice) : delays (d), bothWays (oneDevice), devices (rate, d.outBlock, oneDevice ? 1 : 0)
    {
        REQUIRE (playback != nullptr);
        playback->setTap (&recorder);
    }

    ~Rig()  { playback->setTap (nullptr); }

    void load (const model::Song& song)  { REQUIRE (playback->load (song, error)); }

    // `blocks` of the output, and as much of the input as goes by with them.
    void run (int blocks)
    {
        juce::Random r (3);
        for (int i = 0; i < blocks; ++i)
        {
            const auto stamp = now + delays.outAhead;
            juce::AudioBuffer<float> out (2, delays.outBlock);
            out.clear();

            if (bothWays)
            {
                // Heard the whole way round, late by the two delays.
                juce::AudioBuffer<float> in (1, delays.outBlock);
                for (int s = 0; s < delays.outBlock; ++s)
                    in.setSample (0, s, airAt (now + s - delays.inLatency));
                devices.process (out, nullptr, &in);
            }
            else
            {
                const auto ns = (std::uint64_t) (startNs + (double) stamp * 1.0e9 / rate);
                devices.process (out, &ns);
            }

            const auto from = (bothWays ? now : stamp) + delays.outLatency;
            air.resize ((size_t) std::max<std::int64_t> ((std::int64_t) air.size(), from + delays.outBlock + 8192), 0.0f);
            for (int s = 0; s < delays.outBlock; ++s)
                air[(size_t) (from + s)] = out.getSample (0, s);
            heard.insert (heard.end(), out.getReadPointer (0), out.getReadPointer (0) + delays.outBlock);
            now += delays.outBlock;

            while (! bothWays && captured + delays.inBlock <= now)
            {
                std::vector<float> in ((size_t) delays.inBlock);
                for (int s = 0; s < delays.inBlock; ++s)
                    in[(size_t) s] = airAt (captured + s - delays.inLatency);
                const float* channels[] = { in.data() };
                const auto jitter = delays.jitterNs > 0 ? r.nextInt (2 * delays.jitterNs) - delays.jitterNs : 0;
                recorder.input (channels, 1, delays.inBlock, startNs + (double) captured * 1.0e9 / rate + jitter);
                captured += delays.inBlock;
            }
        }
    }

    float airAt (std::int64_t at) const  { return at >= 0 && at < (std::int64_t) air.size() ? air[(size_t) at] : 0.0f; }

    // The song from `beat`, as it leaves the device.
    std::vector<float> play (double beat, int blocks)
    {
        playback->setPositionBeat (beat);
        playback->play();
        heard.clear();
        run (blocks);
        playback->stop();
        run (2);
        auto out = heard;
        out.erase (out.begin(), out.begin() + playback->getLatencySamples());
        return out;
    }

    Delays delays;
    bool bothWays;
    double startNs = 3.0e14;   // a machine up for a few days
    std::int64_t now = 0, captured = 0;
    std::vector<float> air, heard;
    juce::String error;
    test::ManualAudioDevices devices;
    sync::AudioRecorder recorder;
    std::unique_ptr<sync::CorePlayback> playback = sync::CorePlayback::start (devices.getDeviceManager(), error);
};

// How many samples `b` is behind `a`, and how alike they are there.
std::pair<int, double> lagOf (const std::vector<float>& a, const std::vector<float>& b)
{
    std::pair<int, double> best { 0, -2.0 };
    const auto n = (int) std::min (a.size(), b.size());
    for (int lag = -40; lag <= 40; ++lag)
    {
        double ab = 0.0, aa = 1.0e-12, bb = 1.0e-12;
        for (int i = 4000; i < n - 4000; ++i)
        {
            const double x = a[(size_t) i], y = b[(size_t) (i + lag)];
            ab += x * y;
            aa += x * x;
            bb += y * y;
        }
        if (const auto like = ab / std::sqrt (aa * bb); like > best.second)
            best = { lag, like };
    }
    return best;
}

void checkRoundTrip (Delays d, bool bothWays, double bpm, double beat, int before, bool late = false)
{
    INFO ("out " << d.outBlock << "+" << d.outLatency << ", in " << d.inBlock << "+" << d.inLatency << (bothWays ? ", one device" : "")
                 << ", " << bpm << " BPM from beat " << beat << ", " << before << " blocks before");
    Rig rig (d, bothWays);
    const auto song = tune (bpm, late);
    rig.load (song);
    rig.run (3);
    if (late)
    {
        // It does put the song further behind than it is without.
        Rig plain (d, bothWays);
        plain.load (tune (bpm, false));
        REQUIRE (rig.playback->getLatencySamples() > plain.playback->getLatencySamples());
    }

    juce::TemporaryFile file (".wav");
    using Recorder = sync::AudioRecorder;
    REQUIRE (rig.recorder.start ({ file.getFile(), rate, 1, bothWays ? Recorder::Alignment::sameBlock : Recorder::Alignment::hostTime,
                                   (d.outLatency + d.inLatency) / rate }).wasOk());
    rig.run (before);   // rolling before the song is
    const int blocks = (int) (4.0 * rate / d.outBlock);
    const auto original = rig.play (beat, blocks);
    rig.run (1 + (d.inBlock + d.outAhead + d.outLatency + d.inLatency) / d.outBlock);

    const auto take = rig.recorder.finish();
    REQUIRE (take);
    CHECK (take->complete);
    CHECK (juce::exactlyEqual (take->lostSeconds, 0.0));

    const sync::TempoMap tempo (song);
    const auto place = sync::placeTake (*take, tempo.secondsAt (beat));
    REQUIRE (place);

    auto again = model::Song::create ("Take");
    again.setTempo (bpm, nullptr);
    auto row = again.addGenerator ("Voice", model::Generator::audioType, nullptr);
    auto clip = again.getPlaylist().addAudioClip (row, take->file, tempo.beatAt (place->startSeconds), place->lengthSeconds, nullptr);
    clip.setOffsetSeconds (place->offsetSeconds, nullptr);
    rig.playback->startOver();
    rig.load (again);
    const auto [lag, like] = lagOf (original, rig.play (beat, blocks));
    CHECK (std::abs (lag) <= 1);
    CHECK (like > 0.98);
}
} // namespace

TEST_CASE ("A take lands where it was played, whatever the two devices' delays", "[recorder]")
{
    checkRoundTrip ({ 512, 512, 0, 0, 600, 0 }, false, 120.0, 0.0, 0);
    checkRoundTrip ({ 128, 1024, 447, 68, 204, 400000 }, false, 97.0, 3.0, 40);
    checkRoundTrip ({ 1024, 240, 90, 1300, 1100, 400000 }, false, 141.0, 1.5, 0);
    // A jittered stamp or two and no more: few blocks in the whole take.
    checkRoundTrip ({ 480, 4096, 20, 20, 500, 100000 }, false, 120.0, 2.25, 9);
    checkRoundTrip ({ 256, 512, 447, 68, 400, 400000 }, false, 120.0, 2.0, 5, true);
}

TEST_CASE ("A take from a device opened both ways lands where it was played", "[recorder]")
{
    // Never less than a block round: one goes out as the one before it came in.
    checkRoundTrip ({ 512, 512, 512, 0, 0, 0 }, true, 120.0, 0.0, 0);
    checkRoundTrip ({ 256, 256, 700, 411, 0, 0 }, true, 97.0, 3.0, 25);
    checkRoundTrip ({ 1024, 1024, 1500, 90, 0, 0 }, true, 141.0, 1.5, 3);
    checkRoundTrip ({ 512, 512, 700, 411, 0, 0 }, true, 120.0, 2.0, 5, true);
}

TEST_CASE ("What the disk was too slow for is silence, and the rest stays in place", "[recorder]")
{
    sync::AudioRecorder recorder;
    juce::TemporaryFile file (".wav");
    REQUIRE (recorder.start ({ file.getFile(), 8000.0, 1, sync::AudioRecorder::Alignment::hostTime, 0.0 }).wasOk());

    // Blocks as fast as they go, far faster than any device's: some find the
    // ring full. Each sample says which it is.
    constexpr int block = 1000, blocks = 1500;
    std::vector<float> in ((size_t) block);
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < block; ++i)
            in[(size_t) i] = (float) (b * block + i + 1) / (float) (1 << 22);
        const float* channels[] = { in.data() };
        recorder.input (channels, 1, block, -1.0);
        if (b % 200 == 0)
            juce::Thread::sleep (30);
    }
    const auto take = recorder.finish();
    REQUIRE (take);
    CHECK (take->lostSeconds > 0.0);
    CHECK_FALSE (take->songAtStart);

    juce::WavAudioFormat wav;
    const std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (file.getFile().createInputStream().release(), true));
    REQUIRE (reader != nullptr);
    REQUIRE (reader->lengthInSamples == block * blocks);
    juce::AudioBuffer<float> read (1, block * blocks);
    reader->read (&read, 0, block * blocks, 0, true, true);
    int silent = 0, wrong = 0;
    for (int i = 0; i < block * blocks; ++i)
    {
        const auto x = read.getSample (0, i);
        if (juce::exactlyEqual (x, 0.0f))
            ++silent;
        else if (juce::roundToInt (x * (float) (1 << 22)) != i + 1)
            ++wrong;
    }
    CHECK (wrong == 0);
    CHECK (silent == juce::roundToInt (take->lostSeconds * 8000.0));
}

TEST_CASE ("A take is a file that opens before it is finished", "[recorder]")
{
    sync::AudioRecorder recorder;
    juce::TemporaryFile file (".wav");
    REQUIRE (recorder.start ({ file.getFile(), 8000.0, 2, sync::AudioRecorder::Alignment::hostTime, 0.0 }).wasOk());
    std::vector<float> in (8000, 1.0f);
    const float* channels[] = { in.data() };
    for (int i = 0; i < 3; ++i)
        recorder.input (channels, 1, 8000, -1.0);

    juce::WavAudioFormat wav;
    std::int64_t there = 0;
    for (int i = 0; i < 200 && there == 0; ++i)
    {
        juce::Thread::sleep (10);
        const std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (file.getFile().createInputStream().release(), true));
        there = reader != nullptr ? reader->lengthInSamples : 0;
    }
    CHECK (there >= 16000);
    CHECK (juce::exactlyEqual (recorder.takePeak (0), 1.0f));
    CHECK (juce::exactlyEqual (recorder.takePeak (0), 0.0f));

    const auto take = recorder.finish();
    REQUIRE (take);
    CHECK (take->clipped);
    CHECK_FALSE (recorder.finish());
}

namespace
{
// Where a click begins in `out`: a sample after 30 ms of silence.
std::vector<int> onsets (const std::vector<float>& out)
{
    std::vector<int> found;
    int quiet = 100000;
    for (int i = 0; i < (int) out.size(); ++i)
    {
        if (std::abs (out[(size_t) i]) > 1.0e-3f)
        {
            if (quiet > (int) (0.03 * rate))
                found.push_back (i);
            quiet = 0;
        }
        else
            ++quiet;
    }
    return found;
}
} // namespace

TEST_CASE ("A bar is counted in, and the song's first beat is the one after it", "[recorder]")
{
    for (const bool late : { false, true })
        for (const int block : { 128, 480, 1024 })
        {
            INFO ("block " << block << (late ? ", heard late" : ""));
            Rig rig ({ block, block, 0, 0, 0, 0 }, false);
            // Silent but for the clicks, 3/4 at 150 BPM: a beat is 19200 samples.
            auto song = tune (150.0, late);
            song.getGenerator (0).setMuted (true, nullptr);
            song.addTimeSigChange (0.0, { 3, 4 }, nullptr);
            rig.load (song);
            rig.run (2);
            rig.playback->setMetronome (true);
            rig.playback->setPositionBeat (6.0);
            rig.playback->playCountedIn (1);
            CHECK (rig.playback->isPlaying());
            rig.heard.clear();
            rig.run ((int) (3.4 * rate / block));

            const auto clicks = onsets (rig.heard);
            REQUIRE (clicks.size() == 9);
            for (size_t i = 0; i < clicks.size(); ++i)
                CHECK (std::abs (clicks[i] - (int) i * 19200 - clicks[0]) <= 1);
            CHECK (clicks[0] <= 2);

            // Taken back while it is counted in: the song stays where it was.
            rig.playback->stop();
            rig.playback->setPositionBeat (3.0);
            rig.playback->playCountedIn (1);
            rig.run (20);
            rig.playback->stop();
            rig.run (4);
            rig.heard.clear();
            rig.run ((int) (2.0 * rate / block));
            CHECK (onsets (rig.heard).empty());
            CHECK (std::abs (rig.playback->getPositionBeat() - 3.0) < 1.0e-6);

            // And none of it without being asked for.
            rig.playback->setMetronome (false);
            CHECK (onsets (rig.play (3.0, (int) (1.0 * rate / block))).empty());
        }
}
