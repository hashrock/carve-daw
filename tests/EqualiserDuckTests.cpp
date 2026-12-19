// The EQ's ducking bands and the map of where two sounds clash, through the
// previewer its window draws with (plugins::EffectPreviewer), which runs the
// kernel playback runs.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "kernels/effects/Equaliser.h"
#include "model/SongModel.h"
#include "plugins/EffectTypes.h"
#include "sync/CoreRender.h"
#include "sync/ModelInstances.h"

using namespace carve;

namespace
{
    using Eq = kernels::effects::Equaliser;

    constexpr double rate = 48000.0;
    constexpr size_t second = 48000;

    std::vector<float> tone (double hz, double gain, size_t length = 2 * second)
    {
        std::vector<float> out (length);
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

    double levelDb (const std::vector<float>& x, double hz, size_t from, size_t to)
    {
        double re = 0.0, im = 0.0;
        for (size_t i = from; i < to; ++i)
        {
            const auto phase = juce::MathConstants<double>::twoPi * hz * (double) i / rate;
            re += x[i] * std::cos (phase);
            im += x[i] * std::sin (phase);
        }
        return 20.0 * std::log10 (2.0 * std::hypot (re, im) / (double) (to - from));
    }

    std::vector<float> defaults()
    {
        std::vector<float> values;
        for (const auto& p : Eq::parameters)
            values.push_back (p.defaultValue);
        return values;
    }

    void duck (std::vector<float>& values, int band, float range)
    {
        values[(size_t) Eq::duckParameter (band, Eq::duckOn)] = 1.0f;
        values[(size_t) Eq::duckParameter (band, Eq::duckRange)] = range;
    }

    std::vector<float> through (const std::vector<float>& values, const std::vector<float>& input,
                                const std::vector<float>& sidechain = {}, size_t blockSize = 480)
    {
        const auto previewer = plugins::findEffectDescriptor ("4bandEq")->makePreviewer();
        previewer->prepare (rate, (int) blockSize, values);
        auto left = input, right = input;
        for (size_t at = 0; at < input.size(); at += blockSize)
            previewer->process (values, left.data() + at, right.data() + at, sidechain.empty() ? nullptr : sidechain.data() + at,
                                (int) std::min (blockSize, input.size() - at), (double) at / rate);
        return left;
    }
}

TEST_CASE ("An EQ band ducks while the other track sounds in it, by its range, and comes back", "[eq-duck]")
{
    auto values = defaults();
    values[Eq::midFreq1] = 400.0f;
    values[Eq::midQ1] = 2.0f;
    duck (values, 1, -12.0f);

    // The other track sounds over the first half alone.
    auto other = tone (400.0, 0.5, 3 * second);
    std::fill (other.begin() + second, other.end(), 0.0f);
    const auto input = sum (tone (400.0, 0.2, 3 * second), sum (tone (60.0, 0.2, 3 * second), tone (5000.0, 0.2, 3 * second)));
    const auto out = through (values, input, other);

    const auto change = [&] (double hz, size_t from, size_t to) { return levelDb (out, hz, from, to) - levelDb (input, hz, from, to); };
    CHECK (std::abs (change (400.0, second / 2, second) + 12.0) < 0.1);
    for (const auto hz : { 60.0, 5000.0 })
        CHECK (std::abs (change (hz, second / 2, second)) < 0.15);
    // Gone well before the next bar, and then every sample is the plain EQ's.
    CHECK (std::abs (change (400.0, second + second / 2, second + second * 3 / 4)) < 0.2);
    auto still = values;
    still[(size_t) Eq::duckParameter (1, Eq::duckOn)] = 0.0f;
    const auto off = through (still, input);
    CHECK (std::equal (out.end() - 4800, out.end(), off.end() - 4800));
    // Nor does it depend on the blocks it comes in.
    CHECK ((out == through (values, input, other, 64)));
}

TEST_CASE ("The EQ's shelves duck what is past their corner", "[eq-duck]")
{
    const auto input = sum (tone (40.0, 0.2), sum (tone (900.0, 0.2), tone (15000.0, 0.2)));
    const auto changeOf = [&] (int band, double otherHz, double hz)
    {
        auto values = defaults();
        values[Eq::lowFreq] = 120.0f;
        values[Eq::highFreq] = 7000.0f;
        values[Eq::lowQ] = values[Eq::highQ] = 0.7f;
        duck (values, band, -12.0f);
        const auto out = through (values, input, tone (otherHz, 0.8));
        return levelDb (out, hz, second, 2 * second) - levelDb (input, hz, second, 2 * second);
    };
    CHECK (changeOf (0, 50.0, 40.0) < -11.0);
    CHECK (std::abs (changeOf (0, 50.0, 900.0)) < 0.3);
    CHECK (changeOf (3, 14000.0, 15000.0) < -10.5);
    CHECK (std::abs (changeOf (3, 14000.0, 900.0)) < 0.3);
}

TEST_CASE ("With nothing to duck under, the EQ is the plain EQ to the bit", "[eq-duck]")
{
    auto values = defaults();
    values[Eq::lowGain] = 5.0f;
    values[Eq::midFreq1] = 60.0f;
    values[Eq::midGain1] = -7.0f;
    values[Eq::highGain] = 3.0f;
    const auto input = sum (tone (70.0, 0.4), tone (1300.0, 0.3));
    const auto plain = through (values, input);

    auto ducking = values;
    for (int band = 0; band < Eq::numBands; ++band)
        duck (ducking, band, -18.0f);
    CHECK ((through (ducking, input) == plain));                                     // no track picked
    CHECK ((through (ducking, input, std::vector<float> (input.size())) == plain));    // one that is silent
    CHECK ((through (values, input, tone (70.0, 0.8)) == plain));                      // one, and no band ducking

    // One that sounds elsewhere does not move a low band. Faded in: a tone
    // that starts at once has lows in its start, and they are heard.
    auto high = tone (3000.0, 0.8);
    for (size_t i = 0; i < 9600; ++i)
        high[i] *= (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::pi * (double) i / 9600.0));
    auto low = values;
    duck (low, 1, -18.0f);
    CHECK ((through (low, input, high) == plain));
}

TEST_CASE ("A kick's tail lets a band go before the next beat, however loud the kick is", "[eq-duck]")
{
    // What Duck starts at, on a band moved down from where it starts.
    auto values = defaults();
    values[Eq::midFreq1] = 58.0f;
    values[Eq::midQ1] = 1.2f;
    duck (values, 1, -12.0f);

    const auto beat = (size_t) (rate * 60.0 / 128.0);
    for (const auto loud : { 1.6, 0.4, 0.1 })
    {
        std::vector<float> kick (4 * beat);
        double phase = 0.0;
        for (size_t i = 0; i < kick.size(); ++i)
        {
            const auto t = (double) (i % beat) / rate;
            phase = i % beat == 0 ? 0.0 : phase + (45.0 + 120.0 * std::exp (-t * 30.0)) / rate;
            kick[i] = (float) (loud * std::sin (juce::MathConstants<double>::twoPi * phase) * std::exp (-t * 9.0));
        }
        const auto previewer = plugins::findEffectDescriptor ("4bandEq")->makePreviewer();
        previewer->prepare (rate, 50, values);
        std::vector<float> left (kick.size(), 0.1f), right = left, down;
        for (size_t at = 0; at + 50 <= kick.size(); at += 50)
        {
            previewer->process (values, left.data() + at, right.data() + at, kick.data() + at, 50, 0.0);
            if (at >= 3 * beat)
                down.push_back (-previewer->bandReductionDb (1));
        }
        const auto share = [&down] (auto&& test) { return (double) std::count_if (down.begin(), down.end(), test) / (double) down.size(); };
        INFO ("kick at " << loud);
        CHECK (*std::max_element (down.begin(), down.end()) > 11.0f);
        CHECK (share ([] (float r) { return r >= 9.0f; }) < 0.5);
        CHECK (share ([] (float r) { return r < 3.0f; }) > 0.3);
        CHECK (down.back() < 1.0f);
    }
}

TEST_CASE ("Ducking as fast and as far as it goes makes no step in the sound", "[eq-duck]")
{
    auto values = defaults();
    values[Eq::midFreq1] = 100.0f;
    duck (values, 1, Eq::deepestRange);
    values[Eq::duckAttack] = Eq::parameters[Eq::duckAttack].start;
    values[Eq::duckRelease] = Eq::parameters[Eq::duckRelease].start;
    auto other = tone (100.0, 0.9);
    for (size_t i = 0; i < other.size(); ++i)
        if ((i / 6000) % 2 == 1)
            other[i] = 0.0f;
    const auto out = through (values, tone (100.0, 0.5), other);
    // The tone itself moves 0.0065 a sample; a step would be a good part of 0.5.
    auto most = 0.0f;
    for (size_t i = 1; i < out.size(); ++i)
        most = std::max (most, std::abs (out[i] - out[i - 1]));
    CHECK (most < 0.04f);
}

TEST_CASE ("Two sounds clash where both are loud, near in level and near in pitch", "[eq-duck]")
{
    constexpr int bins = 2048;
    const auto spectrum = [] (const std::vector<float>& x) { return plugins::spectrogram (x, 0, (std::int64_t) x.size(), 8, 4096, bins); };
    const auto most = [&] (const std::vector<float>& a, const std::vector<float>& b)
    {
        const auto map = plugins::clashesOf (spectrum (a), spectrum (b), rate / (2.0 * bins));
        REQUIRE (map.frames == 8);
        return *std::max_element (map.amount.begin(), map.amount.end());
    };
    CHECK (most (tone (440.0, 0.3), tone (450.0, 0.25)) > 0.95f);
    CHECK (most (tone (440.0, 0.3), tone (1200.0, 0.3)) < 0.05f);      // apart in pitch
    CHECK (most (tone (440.0, 0.3), tone (450.0, 0.05)) < 0.05f);      // one covers the other
    CHECK (most (tone (440.0, 0.002), tone (450.0, 0.002)) < 0.05f);   // both too quiet
    // A faint harmonic beside its own loud note is not worth a light.
    CHECK (most (sum (tone (100.0, 0.5), tone (2000.0, 0.01)), sum (tone (300.0, 0.5), tone (2010.0, 0.01))) < 0.05f);
}

TEST_CASE ("An EQ's preview ducks as the song does, and its track goes with the effect", "[sync][preview][eq-duck]")
{
    auto song = model::Song::create ("Duck");
    auto kick = song.addGenerator ("Kick", model::Generator::gabberKickType, nullptr);
    auto kickPattern = kick.createPattern (nullptr, 4.0);
    for (int beat = 0; beat < 4; beat += 2)
        kickPattern.addNote (beat, 0.5, 36, 110, nullptr);
    auto bass = song.addGenerator ("Bass", "internal-synth", nullptr);
    auto bassPattern = bass.createPattern (nullptr, 4.0);
    bassPattern.addNote (0.0, 4.0, 36, 100, nullptr);
    for (int bar = 0; bar < 2; ++bar)
    {
        song.getPlaylist().addClip (kick, kickPattern, bar * 4.0, nullptr);
        song.getPlaylist().addClip (bass, bassPattern, bar * 4.0, nullptr);
    }
    auto eq = bass.getEffectChain().addEffect ("4bandEq", nullptr, nullptr);
    auto after = bass.getEffectChain().addEffect ("compressor", nullptr, nullptr);
    sync::storeMadeUpPluginStates (song);
    eq.setDuckSourceId (kick.getId(), nullptr);
    CHECK (eq.getSidechainSourceId() == kick.getId());
    // Under this name an older version would play the kick through the EQ.
    CHECK_FALSE (eq.state.hasProperty (model::ids::sidechainSource));

    auto values = defaults();
    values[Eq::midFreq1] = 65.0f;
    values[Eq::midQ1] = 1.0f;
    duck (values, 1, -15.0f);
    for (size_t i = 0; i < values.size(); ++i)
        eq.getInternalState().setProperty (Eq::parameters[i].property, values[i], nullptr);

    const auto render = [&song] (const juce::String& effect)
    {
        juce::String error;
        auto preview = sync::CorePreview::prepare (song, effect, {}, std::nullopt, error);
        INFO (error.toStdString());
        REQUIRE (preview != nullptr);
        auto signals = preview->run (error);
        REQUIRE (signals.has_value());
        return *signals;
    };
    const auto in = render (eq.getId()), out = render (after.getId());
    REQUIRE (in.sidechain.size() == in.input.size());
    const auto previewer = plugins::findEffectDescriptor ("4bandEq")->makePreviewer();
    const auto run = [&] (const std::vector<float>& sidechain)
    {
        return plugins::previewOutput (*previewer, values, in.sampleRate, in.input, sidechain, 0, (std::int64_t) in.input.size(), 0);
    };
    const auto worst = [&out] (const std::vector<float>& x)
    {
        auto most = 0.0f;
        for (size_t i = 0; i < x.size(); ++i)
            most = std::max (most, std::abs (x[i] - out.input[i]));
        return most;
    };
    CHECK (worst (run (in.sidechain)) < 1.0e-3f);
    CHECK (worst (run ({})) > 0.02f);

    song.removeGenerator (kick, nullptr);
    CHECK (eq.getSidechainSourceId().isEmpty());
}

TEST_CASE ("Each note is ducked under by its own peak, and what is faint beside them is not", "[eq-duck]")
{
    auto values = defaults();
    values[Eq::midFreq1] = 440.0f;
    values[Eq::midQ1] = 1.4f;
    duck (values, 1, -12.0f);

    // A loud note, then one under it by so much, a gap after each.
    const auto deepestUnder = [&] (double byDb)
    {
        auto other = tone (440.0, 0.8, second);
        for (size_t i = 0; i < other.size(); ++i)
        {
            const auto into = (double) (i % (second / 2)) / (second / 2);
            const auto shape = std::min ({ 1.0, into * 12.0, std::max (0.0, (0.72 - into) * 10.0) });
            other[i] *= (float) (shape * (i < second / 2 ? 1.0 : std::pow (10.0, -byDb / 20.0)));
        }
        const auto previewer = plugins::findEffectDescriptor ("4bandEq")->makePreviewer();
        previewer->prepare (rate, 480, values);
        std::vector<float> left (other.size(), 0.1f), right = left;
        auto deepest = 0.0f;
        for (size_t at = 0; at < other.size(); at += 480)
        {
            previewer->process (values, left.data() + at, right.data() + at, other.data() + at, 480, 0.0);
            if (at >= second * 6 / 10 && at < second * 8 / 10)
                deepest = std::min (deepest, previewer->bandReductionDb (1));
        }
        return deepest;
    };
    CHECK (deepestUnder (0.0) < -11.5f);
    CHECK (deepestUnder (12.0) < -11.5f);
    CHECK (deepestUnder (40.0) > -0.5f);   // less the 6 dB forgotten in between
}
