// The Multiband Compressor and Limiter: what each band does on its own, through
// the previewers their windows draw with (plugins::EffectPreviewer), which run
// the kernels playback runs.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "kernels/multiband/MultibandCompressor.h"
#include "kernels/multiband/MultibandLimiter.h"
#include "plugins/EffectTypes.h"
#include "plugins/LimiterPlugin.h"
#include "plugins/LiveShared.h"

using namespace carve;

namespace
{
    using Comp = kernels::multiband::MultibandCompressor;
    using Limit = kernels::multiband::MultibandLimiter;

    constexpr double rate = 48000.0;
    constexpr size_t seconds = 2;

    std::vector<float> tone (double hz, double gain)
    {
        std::vector<float> out (seconds * (size_t) rate);
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = (float) (gain * std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / rate));
        return out;
    }

    std::vector<float> sum (std::vector<float> a, const std::vector<float>& b)
    {
        for (size_t i = 0; i < a.size(); ++i)
            a[i] += b[i];
        return a;
    }

    // The level of one tone in the second half of `x`, once all has settled.
    double levelDb (const std::vector<float>& x, double hz)
    {
        double re = 0.0, im = 0.0;
        const auto from = x.size() / 2;
        for (size_t i = from; i < x.size(); ++i)
        {
            const auto phase = juce::MathConstants<double>::twoPi * hz * (double) i / rate;
            re += x[i] * std::cos (phase);
            im += x[i] * std::sin (phase);
        }
        return 20.0 * std::log10 (2.0 * std::hypot (re, im) / (double) (x.size() - from));
    }

    template <typename K>
    std::vector<float> defaults()
    {
        std::vector<float> values;
        for (const auto& p : K::parameters)
            values.push_back (p.defaultValue);
        return values;
    }

    std::vector<float> through (const char* type, const std::vector<float>& values, const std::vector<float>& input,
                                const std::vector<float>& sidechain = {})
    {
        const auto previewer = plugins::findEffectDescriptor (type)->makePreviewer();
        previewer->prepare (rate, 480, values);
        auto left = input, right = input;
        for (size_t at = 0; at < input.size(); at += 480)
            previewer->process (values, left.data() + at, right.data() + at, sidechain.empty() ? nullptr : sidechain.data() + at,
                                480, (double) at / rate);
        return left;
    }
}

TEST_CASE ("The Multiband Compressor with nothing to take off leaves every level as it was", "[multiband]")
{
    auto values = defaults<Comp>();
    for (int band = 0; band < Comp::previewBands; ++band)
        values[(size_t) Comp::parameterOf (band, Comp::ratio)] = 1.0f;

    // On the corners too, where two bands share a tone.
    for (const auto hz : { 50.0, 120.0, 600.0, 2500.0, 9000.0 })
    {
        const auto out = through ("carveMultibandComp", values, tone (hz, 0.5));
        INFO (hz << " Hz");
        CHECK (std::abs (levelDb (out, hz) - levelDb (tone (hz, 0.5), hz)) < 0.05);
    }
}

TEST_CASE ("A sidechain on the low band alone takes the lows down and leaves the rest", "[multiband]")
{
    auto values = defaults<Comp>();
    for (int band = 0; band < Comp::previewBands; ++band)
    {
        values[(size_t) Comp::parameterOf (band, Comp::thresholdDb)] = -20.0f;
        values[(size_t) Comp::parameterOf (band, Comp::ratio)] = 4.0f;
    }

    // A bass quiet enough that its own level sets nothing off.
    const auto bass = sum (tone (55.0, 0.05), tone (700.0, 0.05));
    const auto kick = tone (50.0, 0.8);
    const auto alone = through ("carveMultibandComp", values, bass);
    const auto ducked = through ("carveMultibandComp", values, bass, kick);

    CHECK (levelDb (alone, 55.0) - levelDb (ducked, 55.0) > 8.0);
    CHECK (std::abs (levelDb (alone, 700.0) - levelDb (ducked, 700.0)) < 0.1);

    SECTION ("and with its switch off it hears itself")
    {
        values[(size_t) Comp::parameterOf (0, Comp::sidechainOn)] = 0.0f;
        CHECK (std::abs (levelDb (alone, 55.0) - levelDb (through ("carveMultibandComp", values, bass, kick), 55.0)) < 0.01);
    }
}

TEST_CASE ("The Multiband Limiter holds the ceiling, and a loud low leaves the mids alone", "[multiband]")
{
    auto values = defaults<Limit>();
    values[Limit::inputDb] = 12.0f;
    const auto mids = tone (700.0, 0.05);
    const auto out = through ("carveMultibandLimiter", values, sum (tone (50.0, 0.9), mids));

    const auto ceiling = juce::Decibels::decibelsToGain (values[Limit::ceilingDb]);
    CHECK (std::all_of (out.begin(), out.end(), [ceiling] (float x) { return std::abs (x) <= ceiling + 1.0e-6f; }));

    // The low band's -6, and the little of the tone the mid band has.
    CHECK (levelDb (out, 50.0) < -4.0);
    CHECK (std::abs (levelDb (out, 700.0) - (levelDb (mids, 700.0) + 12.0)) < 0.5);

    // One limiter over all of it takes the mids down with the lows.
    const auto single = through ("carveLimiter", { 12.0f, -0.3f, 100.0f }, sum (tone (50.0, 0.9), mids));
    CHECK (levelDb (out, 700.0) - levelDb (single, 700.0) > 6.0);
}

TEST_CASE ("A band listened to alone is that band, before and after", "[multiband]")
{
    auto values = defaults<Comp>();
    values[(size_t) Comp::parameterOf (0, Comp::ratio)] = 8.0f;
    const auto input = sum (tone (50.0, 0.8), tone (900.0, 0.3));
    const auto previewer = plugins::findEffectDescriptor ("carveMultibandComp")->makePreviewer();
    const auto run = [&] (int band, bool before)
    {
        previewer->listenTo (band, before);
        return plugins::previewOutput (*previewer, values, rate, input, {}, 0, (std::int64_t) input.size(), 0);
    };

    const auto in = run (1, true), out = run (1, false), mid = run (2, false);
    CHECK (std::abs (levelDb (in, 50.0) - levelDb (input, 50.0)) < 0.3);
    CHECK (levelDb (in, 900.0) < levelDb (input, 900.0) - 40.0);
    CHECK (levelDb (in, 50.0) - levelDb (out, 50.0) > 6.0);
    CHECK (levelDb (mid, 50.0) < levelDb (input, 50.0) - 25.0);
}

TEST_CASE ("Every gain reduction meter reads zero or less", "[multiband]")
{
    // The window's meter takes it so. The Limiter publishes a positive
    // number, and its meter once stood still.
    const juce::String key = "meter-test";
    const auto shared = plugins::LiveShared::obtain<plugins::LimiterKernel> (key);
    shared->gainReductionDb.store (6.0f);
    CHECK (plugins::findEffectDescriptor ("carveLimiter")->gainReductionOf (key)() < -5.9f);
}
