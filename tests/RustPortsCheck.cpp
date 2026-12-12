#include "RustPortsCheck.h"

#include <iostream>
#include <memory>
#include <type_traits>
#include <vector>

#include "plugins/BitcrusherPlugin.h"
#include "plugins/BuiltinEffects.h"
#include "plugins/BusCompressorPlugin.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/LimiterPlugin.h"
#include "plugins/MeteredCompressorPlugin.h"

namespace carve::test
{

#ifdef CARVE_RUST_WAVETABLE

namespace
{
    struct Result
    {
        size_t samples = 0, differing = 0;
        float largest = 0.0f;

        // Meter readings (and the latency) that differ.
        size_t meters = 0;
    };

    // What one render is: a rate, and how the parameters behave.
    enum class Moves { defaults, fixed, everyBlock };

    template <typename K>
    std::array<float, kernels::numParameters<K>> valuesAt (juce::Random& random, bool atDefaults)
    {
        std::array<float, kernels::numParameters<K>> values {};

        for (size_t i = 0; i < values.size(); ++i)
        {
            const auto& p = K::parameters[i];

            if (atDefaults)
            {
                values[i] = p.defaultValue;
                continue;
            }

            const juce::NormalisableRange<float> range (p.start, p.end, p.interval, p.skew);
            // The ends as often as the middle: that is where clamps and
            // rounding go wrong.
            const auto r = random.nextInt (6);
            const auto proportion = r == 0 ? 0.0f : r == 1 ? 1.0f : random.nextFloat();
            values[i] = range.convertFrom0to1 (proportion);
        }

        return values;
    }

    // What a kernel's Shared is told before a render (the same for both
    // sides), for the kernels whose sound depends on it.
    template <typename K>
    void configure (kernels::SharedType<K>& shared, juce::Random& random, double length)
    {
        if constexpr (std::is_same_v<K, kernels::compressor::Compressor>)
        {
            shared.useSidechain.store (random.nextBool(), std::memory_order_relaxed);
        }
        else if constexpr (std::is_same_v<K, kernels::ducker::Ducker>)
        {
            // Kick notes at a tempo that changes now and then, some closer
            // together than a release, past the end too.
            std::vector<kernels::ducker::Trigger> triggers;
            double t = random.nextDouble() * 0.3, secondsPerBeat = 0.5;

            while (t < length + 1.0)
            {
                if (random.nextInt (8) == 0)
                    secondsPerBeat = 0.25 + random.nextDouble() * 0.5;

                triggers.push_back ({ t, secondsPerBeat });
                t += secondsPerBeat * (random.nextBool() ? 1.0 : 0.25 + random.nextDouble());
            }

            shared.setTriggers (std::move (triggers));
        }
        else
        {
            juce::ignoreUnused (shared, random, length);
        }
    }

    // What a kernel reports through its Shared after a block, to compare.
    template <typename K>
    std::vector<double> meters (const kernels::SharedType<K>& shared)
    {
        if constexpr (std::is_same_v<K, kernels::compressor::Compressor>)
            return { shared.reductionDb.load() };
        else if constexpr (std::is_same_v<K, kernels::buscompressor::BusCompressor>)
            return { shared.reductionDb.load(), shared.history.get (0).inputDb, shared.history.get (0).reductionDb,
                     (double) shared.history.getWriteIndex() };
        else if constexpr (std::is_same_v<K, kernels::limiter::Limiter>)
            return { shared.gainReductionDb.load() };
        else if constexpr (std::is_same_v<K, kernels::ducker::Ducker>)
            return { shared.currentGain.load(), shared.sinceTrigger.load() };
        else
            return {};
    }

    template <typename K>
    std::unique_ptr<K> make (kernels::SharedType<K>& shared)
    {
        if constexpr (kernels::hasShared<K>)
            return std::make_unique<K> (shared);
        else
            return std::make_unique<K>();
    }

    // The same input, blocks, parameters, transport and Shared through K
    // (the C++) and kernels::RustPort<K>; how they differ. A third channel
    // carries a sidechain (bursts, like a kick) for the kernels that read one.
    template <typename K>
    Result compare (double sampleRate, Moves moves, int seed)
    {
        using Port = kernels::RustPort<K>;

        constexpr int maxBlock = 512;
        constexpr int length = 48000;
        constexpr int numChannels = 3;

        juce::Random random (seed);
        std::vector<float> input[numChannels];

        for (auto& channel : input)
            channel.resize ((size_t) length);

        // A swept sine with noise on it, past full scale now and then.
        double phase = 0.0;
        for (int i = 0; i < length; ++i)
        {
            const auto hz = 40.0 * std::pow (400.0, (double) i / length);
            phase += juce::MathConstants<double>::twoPi * hz / sampleRate;
            const auto level = 0.3f + 1.0f * (float) ((i / 4000) % 3) * 0.5f;
            input[0][(size_t) i] = level * (float) std::sin (phase) + 0.1f * (random.nextFloat() - 0.5f);
            input[1][(size_t) i] = level * (float) std::cos (phase * 1.01) + 0.1f * (random.nextFloat() - 0.5f);

            const auto sinceBurst = i % 11025;
            input[2][(size_t) i] = sinceBurst < 2000 ? (float) (std::sin (sinceBurst * 0.02) * (1.0 - sinceBurst / 2000.0)) : 0.0f;
        }

        std::vector<float> cpp[numChannels], rust[numChannels];
        for (int ch = 0; ch < numChannels; ++ch)
            cpp[ch] = rust[ch] = input[ch];

        auto values = valuesAt<K> (random, moves == Moves::defaults);

        kernels::SharedType<K> sharedCpp, sharedRust;
        const auto configSeed = random.nextInt();
        juce::Random configA (configSeed), configB (configSeed);
        configure<K> (sharedCpp, configA, length / sampleRate);
        configure<K> (sharedRust, configB, length / sampleRate);

        auto original = make<K> (sharedCpp);
        auto port = make<Port> (sharedRust);
        const kernels::ProcessSpec spec { sampleRate, maxBlock, values };
        original->prepare (spec);
        port->prepare (spec);

        Result result;

        if constexpr (requires { original->latencySamples(); })
            if (! juce::exactlyEqual (original->latencySamples(), port->latencySamples()))
                ++result.meters;

        // Stopped for a while now and then, from a place in the song.
        double time = random.nextDouble() * 2.0;
        bool playing = random.nextInt (4) != 0;

        for (int start = 0; start < length;)
        {
            const auto n = juce::jmin (length - start, 1 + random.nextInt (maxBlock));

            if (moves == Moves::everyBlock)
                values = valuesAt<K> (random, false);

            if (random.nextInt (16) == 0)
                playing = ! playing;

            float* a[numChannels], * b[numChannels];
            for (int ch = 0; ch < numChannels; ++ch)
            {
                a[ch] = cpp[ch].data() + start;
                b[ch] = rust[ch].data() + start;
            }

            kernels::ProcessBlock block;
            block.numChannels = numChannels;
            block.numSamples = n;
            block.parameters = values;
            block.playing = playing;
            block.time = time;

            block.channels = a;
            original->process (block);
            block.channels = b;
            port->process (block);

            const auto x = meters<K> (sharedCpp), y = meters<K> (sharedRust);
            for (size_t i = 0; i < x.size(); ++i)
                if (! juce::exactlyEqual (x[i], y[i]))
                    ++result.meters;

            if (playing)
                time += n / sampleRate;

            start += n;
        }

        for (int ch = 0; ch < numChannels; ++ch)
        {
            for (size_t i = 0; i < cpp[ch].size(); ++i)
            {
                ++result.samples;
                if (! juce::exactlyEqual (cpp[ch][i], rust[ch][i]))
                {
                    ++result.differing;
                    result.largest = juce::jmax (result.largest, std::abs (cpp[ch][i] - rust[ch][i]));
                }
            }
        }

        return result;
    }

    template <typename Port>
    bool check()
    {
        using K = typename Port::Original;
        Result total;
        int seed = 1;

        for (const auto rate : { 44100.0, 48000.0, 96000.0 })
            for (const auto moves : { Moves::defaults, Moves::fixed, Moves::fixed, Moves::everyBlock, Moves::everyBlock })
            {
                const auto r = compare<K> (rate, moves, seed++);
                total.samples += r.samples;
                total.differing += r.differing;
                total.largest = juce::jmax (total.largest, r.largest);
                total.meters += r.meters;
            }

        const auto same = total.differing == 0 && total.meters == 0;
        std::cout << (same ? "  same    " : "  DIFFER  ") << K::info.xmlTypeName << ": "
                  << total.samples << " samples";

        if (total.differing > 0)
            std::cout << ", " << total.differing << " differ, by up to "
                      << juce::Decibels::gainToDecibels (total.largest, -400.0f) << " dBFS";

        if (total.meters > 0)
            std::cout << ", " << total.meters << " meter readings differ";

        std::cout << "\n";
        return same;
    }
} // namespace

int runRustPortChecks()
{
    std::cout << "The C++ kernels and their carve-core ports, through the same input and moves:\n";

    int failed = 0;
    // A port adds its line here.
    failed += check<plugins::BitcrusherKernel>() ? 0 : 1;
    failed += check<plugins::FilterKernel>() ? 0 : 1;
    // Dynamics and EQ.
    failed += check<plugins::CompressorKernel>() ? 0 : 1;
    failed += check<plugins::BusCompressorKernel>() ? 0 : 1;
    failed += check<plugins::LimiterKernel>() ? 0 : 1;
    failed += check<plugins::EqualiserKernel>() ? 0 : 1;
    failed += check<plugins::DuckerKernel>() ? 0 : 1;

    std::cout << "\n" << failed << " ported type" << (failed == 1 ? "" : "s") << " differ\n";
    return failed;
}

#else

int runRustPortChecks()
{
    std::cout << "This build has no carve-core (CARVE_RUST_WAVETABLE is off): nothing to compare.\n";
    return 0;
}

#endif

} // namespace carve::test
