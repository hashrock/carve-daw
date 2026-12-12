// The app's own helpers on the master and in front of a kit (the note
// monitor, the master analyzer, the reference player), as kernels: what the
// window reads from each, checked offline without the engine.

#include <cmath>
#include <memory>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "plugins/MasterAnalyzerKernel.h"
#include "plugins/NoteMonitorKernel.h"
#include "plugins/ReferencePlayerKernel.h"

using namespace carve;

namespace
{
    constexpr double rate = 48000.0;
    constexpr int blockSize = 480;

    struct Stereo
    {
        std::vector<float> left = std::vector<float> (blockSize), right = std::vector<float> (blockSize);
        float* channels[2] { left.data(), right.data() };

        void fill (float value)
        {
            std::fill (left.begin(), left.end(), value);
            std::fill (right.begin(), right.end(), value);
        }
    };

    template <typename K>
    void process (kernels::Instance<K>& instance, Stereo& audio, double time, bool playing, bool rendering = false,
                  const std::vector<juce::MidiMessage>& midi = {}, bool allNotesOff = false)
    {
        std::vector<const juce::MidiMessage*> pointers;
        for (const auto& m : midi)
            pointers.push_back (&m);

        kernels::ProcessBlock block;
        block.channels = audio.channels;
        block.numChannels = 2;
        block.numSamples = blockSize;
        block.midi = kernels::MidiView (pointers.data(), pointers.size());
        block.allNotesOff = allNotesOff;
        block.time = time;
        block.playing = playing;
        block.rendering = rendering;
        instance.process (block);
    }
} // namespace

TEST_CASE ("Note monitor: counts hits, tracks held notes, and lets go on all-notes-off or a reset", "[kernels][note-monitor]")
{
    kernels::Instance<plugins::NoteMonitorKernel> monitor;
    monitor.prepare ({ rate, blockSize, {} });
    auto& shared = monitor.getShared();
    Stereo audio;
    audio.fill (0.25f);

    process (monitor, audio, 0.0, true, false, { juce::MidiMessage::noteOn (1, 36, 1.0f), juce::MidiMessage::noteOn (1, 38, 1.0f) });
    CHECK (shared.hitCounts[36].load() == 1);
    CHECK (shared.held[36].load());
    CHECK (shared.held[38].load());
    CHECK (audio.left[10] == 0.25f);   // the audio goes through as it came

    process (monitor, audio, 0.01, true, false, { juce::MidiMessage::noteOff (1, 36), juce::MidiMessage::noteOn (1, 36, 1.0f) });
    CHECK (shared.hitCounts[36].load() == 2);
    CHECK (shared.held[36].load());

    process (monitor, audio, 0.02, true, false, {}, true);
    CHECK_FALSE (shared.held[36].load());
    CHECK_FALSE (shared.held[38].load());

    // A reset keeps the counts the pads compare against, and holds nothing.
    process (monitor, audio, 0.03, true, false, { juce::MidiMessage::noteOn (1, 40, 1.0f) });
    monitor.reset();
    CHECK (shared.hitCounts[36].load() == 2);
    CHECK_FALSE (shared.held[40].load());
}

TEST_CASE ("Master analyzer: measures a played sine after the monitor gain, and nothing in a render", "[kernels][analyzer]")
{
    kernels::Instance<plugins::MasterAnalyzerKernel> analyzer;
    analyzer.prepare ({ rate, blockSize, {} });
    auto& shared = analyzer.getShared();
    shared.monitorGain.store (0.5f);   // -6 dB

    Stereo audio;
    double phase = 0.0;
    const double step = 2.0 * juce::MathConstants<double>::pi * 1000.0 / rate;

    for (int b = 0; b < (int) (3.0 * rate / blockSize); ++b)
    {
        for (int i = 0; i < blockSize; ++i, phase += step)
            audio.left[(size_t) i] = audio.right[(size_t) i] = (float) std::sin (phase);

        process (analyzer, audio, b * blockSize / rate, true);
    }

    // A full-scale sine at half gain: peaks at -6 dB, the two sides the same.
    CHECK (shared.samplePeak[0].load() == Catch::Approx (-6.02).margin (0.05));
    CHECK (shared.correlation.load() == Catch::Approx (1.0).margin (1.0e-6));
    CHECK (shared.balance.load() == Catch::Approx (0.0).margin (1.0e-6));
    // BS.1770 puts a 0 dBFS 1 kHz sine in both channels at about +0.0 LUFS;
    // at -6 dB, about -6.
    CHECK (shared.momentary.load() == Catch::Approx (-6.0).margin (0.5));
    CHECK (std::isfinite (shared.integrated.load()));

    // An export is never measured.
    const auto written = shared.ringWrite.load();
    process (analyzer, audio, 10.0, true, true);
    CHECK (shared.ringWrite.load() == written);

    // A reset request starts the integrated figure over.
    shared.resetRequested.store (true);
    audio.fill (0.0f);
    process (analyzer, audio, 11.0, false);
    CHECK_FALSE (std::isfinite (shared.integrated.load()));
}

TEST_CASE ("Reference player: A passes the mix, B plays the loaded clip, and a render is always the mix", "[kernels][reference]")
{
    kernels::Instance<plugins::ReferencePlayerKernel> player;
    player.prepare ({ rate, blockSize, {} });
    auto& shared = player.getShared();
    shared.matched.store (false);

    // One clip of a constant 0.5, from 0 s for 10 s.
    auto audio = std::make_shared<plugins::ReferencePlayerKernel::Audio>();
    audio->sampleRate = rate;
    audio->samples.setSize (2, (int) (10.0 * rate));
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (audio->samples.getWritePointer (ch), 0.5f, audio->samples.getNumSamples());

    auto program = std::make_shared<plugins::ReferencePlayerKernel::Program>();
    program->sampleRate = rate;
    program->placed.push_back ({ 0, (juce::int64) (10.0 * rate), 0, audio });
    shared.program.publish (program);

    Stereo block;
    auto play = [&] (int numBlocks, bool rendering = false)
    {
        for (int b = 0; b < numBlocks; ++b)
        {
            block.fill (0.1f);   // the mix
            process (player, block, b * blockSize / rate, true, rendering);
        }
    };

    play (4);
    CHECK (block.left.back() == 0.1f);   // A

    shared.listening.store (true);
    play (4);                             // past the 15 ms crossfade
    CHECK (block.left.back() == Catch::Approx (0.5f));
    CHECK (block.right.back() == Catch::Approx (0.5f));

    // Trimmed by -6 dB.
    shared.trimDb.store (-6.0f);
    play (4);
    CHECK (block.left.back() == Catch::Approx (0.5f * juce::Decibels::decibelsToGain (-6.0f)).margin (1.0e-4));

    // An export is the mix, whatever is soloed.
    play (1, true);
    CHECK (block.left.back() == 0.1f);
}
