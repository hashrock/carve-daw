#include "NativeEffectsCheck.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <optional>
#include <vector>

#include "model/DemoSong.h"
#include "model/SampleSongs.h"
#include "model/SongModel.h"
#include "plugins/CorePlugin.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
#include "sync/SongTempo.h"

namespace carve::test
{

namespace
{
    // Every effect carve-core plays natively, by its PLUGIN type.
    constexpr const char* nativeTypes[] = {
        "carveEq", "carveSaturation", "carveDelay", "carveCompressor", "carvePitchShifter",
        "carveFilter", "carveChorus", "carvePhaser", "carveBitcrusher", "carveDistortion",
        "carveStereoImager", "carveReverb", "carveLimiter", "carveOvertop", "carveBusCompressor",
    };

    // Two of the effect's parameters automated, one curve each: straight
    // and curved segments both ways (the gentle and the steep kind), a
    // value past the range's end, and two points at one beat. A third
    // parameter gets a point alone, which holds its value.
    void automate (model::Generator& generator, const model::Effect& effect, int salt)
    {
        const auto parameters = plugins::corePluginParameters (effect.getType());
        for (size_t p = 0; p < parameters.size() && p < 3; ++p)
        {
            const auto& info = parameters[(p + (size_t) salt) % parameters.size()];
            const auto range = info.end - info.start;
            auto lane = generator.addAutomationLane (effect.getId(), info.id, nullptr);
            auto at = [&] (double beat, float share, float curve)
            {
                lane.addPoint (beat, info.start + share * range, nullptr).setCurve (curve, nullptr);
            };
            if (p == 2)
            {
                at (3.0 + salt, 0.7f, 0.0f);
                continue;
            }
            const auto shift = 0.5 * (double) (salt % 4) + (double) p;
            at (0.0, 0.2f, 0.0f);
            at (2.0 + shift, 0.9f, 0.3f);
            at (5.0 + shift, 0.1f, -0.8f);
            at (7.5 + shift, 1.2f, 0.0f);   // past the end: clipped
            at (7.5 + shift, 0.5f, 0.7f);   // at the same beat
            at (11.0 + shift, 0.35f, -0.2f);
            at (14.0, 0.6f, 0.0f);
        }
    }

    // The demo with every native type in it, as described in the header.
    model::Song buildStressSong()
    {
        auto song = model::buildDemoSong();
        auto generators = song.getGenerators();
        jassert (generators.size() >= 3);

        auto group = song.addGroup ("Bus", nullptr);
        auto ret = song.addReturn ("Space", nullptr);

        // Spread over the three tracks: a latent effect (pitch shifter,
        // saturation, limiter) before automated ones on each.
        const std::vector<std::vector<const char*>> chains {
            { "carveSaturation", "carveEq", "carveDelay", "carveCompressor" },
            { "carvePitchShifter", "carveFilter", "carveChorus", "carvePhaser" },
            { "carveBitcrusher", "carveLimiter", "carveDistortion", "carveStereoImager", "carveReverb" },
        };
        int salt = 0;
        for (size_t g = 0; g < 3; ++g)
            for (const auto* type : chains[g])
            {
                auto effect = generators[g].getEffectChain().addEffect (type, nullptr, nullptr);
                automate (generators[g], effect, salt++);
                // The compressor hears another track (its trigger on).
                if (juce::String (type) == "carveCompressor")
                    effect.setSidechainSourceId (generators[1].getId(), nullptr);
            }

        // A ducker, which this app still plays (its triggers are the
        // sync's), after a latent native effect: it is told the time less
        // the latency before it as the native ones are (setDelay).
        auto ducker = generators[1].getEffectChain().addEffect ("carveDucker", nullptr, nullptr);
        song.setDuckerTrigger (ducker, generators[0].getId(), nullptr);

        generators[2].setGroupId (group.getId(), nullptr);
        for (const auto* type : { "carveOvertop", "carveBusCompressor", "carveLimiter" })
            group.getEffectChain().addEffect (type, nullptr, nullptr);
        generators[0].setSendGain (ret.getId(), -6.0f, nullptr);
        generators[1].setSendGain (ret.getId(), -9.0f, nullptr);
        for (const auto* type : { "carvePitchShifter", "carveReverb", "carveDelay" })
            ret.getEffectChain().addEffect (type, nullptr, nullptr);
        for (const auto* type : { "carveEq", "carveSaturation", "carveBusCompressor" })
            song.getMasterBus().getEffectChain().addEffect (type, nullptr, nullptr);

        song.addTempoChange (4.0, 140.0, nullptr);
        song.addTempoChange (10.0, 90.0, nullptr);
        return song;
    }

    struct Compared
    {
        size_t differing = 0, samples = 0;
        float largest = 0.0f, peak = 0.0f;
    };

    std::optional<juce::AudioBuffer<float>> render (const model::Song& song, double rate, bool native, juce::String& error)
    {
        plugins::setNativeEffects (native);
        auto out = sync::renderWithCore (song, rate, sync::songLengthSeconds (song) + 1.0, error);
        plugins::setNativeEffects (true);
        if (! out)
            return std::nullopt;
        return std::move (out->audio);
    }

    Compared compare (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        Compared c;
        if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        {
            c.differing = SIZE_MAX;
            return c;
        }
        for (int ch = 0; ch < a.getNumChannels(); ++ch)
            for (int i = 0; i < a.getNumSamples(); ++i)
            {
                const auto x = a.getSample (ch, i), y = b.getSample (ch, i);
                ++c.samples;
                c.peak = std::max (c.peak, std::abs (x));
                if (std::bit_cast<std::uint32_t> (x) != std::bit_cast<std::uint32_t> (y))
                {
                    ++c.differing;
                    c.largest = std::max (c.largest, std::abs (x - y));
                }
            }
        return c;
    }

    juce::String decibels (float x)
    {
        return x > 0.0f ? juce::String (juce::Decibels::gainToDecibels (x), 1) + " dBFS" : juce::String ("-inf");
    }
}

int runNativeEffectsCheck (const juce::File& dumpFolder)
{
    int failures = 0;
    for (const auto* type : nativeTypes)
        if (plugins::nativeEffect (type) == nullptr)
        {
            std::cout << "FAIL " << type << ": not played natively\n";
            ++failures;
        }

    struct Song
    {
        juce::String name;
        std::function<model::Song()> build;
        std::vector<double> rates;
    };
    std::vector<Song> songs { { "demo", [] { return model::buildDemoSong(); }, { 44100.0 } } };
    const auto names = model::sampleSongNames();
    for (int i = 0; i < names.size(); ++i)
        songs.push_back ({ names[i], [i] { return model::buildSampleSong (i); }, { 44100.0 } });
    songs.push_back ({ "native effects stress", buildStressSong, { 44100.0, 96000.0 } });

    for (const auto& entry : songs)
    {
        const auto song = entry.build();
        if (dumpFolder != juce::File() && entry.name == "native effects stress")
        {
            dumpFolder.createDirectory();
            song.saveToFile (dumpFolder.getChildFile ("native-effects.carve"));
        }
        for (const auto rate : entry.rates)
        {
            sync::fillLiveShared (song, nullptr, rate);
            juce::String error;
            const auto native = render (song, rate, true, error);
            const auto hosted = native ? render (song, rate, false, error) : std::nullopt;
            const auto label = entry.name + " at " + juce::String (rate / 1000.0, 1) + " kHz";
            if (! native || ! hosted)
            {
                std::cout << "FAIL " << label << ": " << error << "\n";
                ++failures;
                continue;
            }
            const auto c = compare (*native, *hosted);
            const bool same = c.differing == 0 && c.peak > 0.0f;
            std::cout << (same ? "ok   " : "FAIL ") << label << ": "
                      << (c.differing == SIZE_MAX ? juce::String ("lengths differ")
                                                  : juce::String ((juce::int64) c.differing) + " of " + juce::String ((juce::int64) c.samples)
                                                        + " samples differ, by up to " + decibels (c.largest) + "; peak "
                                                        + decibels (c.peak))
                      << "\n";
            failures += same ? 0 : 1;
        }
    }
    return failures;
}

}
