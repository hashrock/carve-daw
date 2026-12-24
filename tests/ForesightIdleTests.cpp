// What Foresight leaves undone while nobody can see it: the song's render
// (app/EffectPreviewSource.h) and the pictures' own runs of the effect
// (app/EffectPreviewGraphs.h), with its badge off or its window out of sight.

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "app/EffectPreviewGraphs.h"
#include "app/EffectPreviewSource.h"
#include "app/EqualiserGraph.h"
#include "model/DemoSong.h"
#include "sync/ModelInstances.h"

using namespace carve;

namespace
{
    void pump (int ms)  { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

    template <typename Test>
    bool pumpUntil (Test done, int timeoutMs = 20000)
    {
        const auto end = juce::Time::getMillisecondCounter() + (std::uint32_t) timeoutMs;
        while (! done() && juce::Time::getMillisecondCounter() < end)
            pump (20);
        return done();
    }

    // Longer than the song has to stay still before a render, and a tick.
    constexpr int longerThanSettling = 1300;

    // A render that is always there, and a playhead to move.
    struct Feed : app::EffectPreviewFeed
    {
        std::shared_ptr<plugins::PreviewSignals> signals = std::make_shared<plugins::PreviewSignals>();
        double playhead = 0.0;
        bool wanted = true;

        Feed()
        {
            signals->sampleRate = 32000.0;
            signals->input.assign (32000 * 8, 0.25f);
        }

        std::shared_ptr<const plugins::PreviewSignals> getSignals() const override  { return signals; }
        int getGeneration() const override  { return 1; }
        double getPlayheadSeconds() const override  { return playhead; }
        std::vector<std::pair<juce::String, juce::String>> getTracks() const override  { return {}; }
        juce::String getOverlay() const override  { return {}; }
        void setOverlay (const juce::String&) override {}
        juce::String getSidechainSource() const override  { return {}; }
        void setWanted (bool w) override
        {
            wanted = w;
            sendChangeMessage();   // as the real one does
        }
        juce::String getStatus() const override  { return {}; }
        double beatAt (double s) const override  { return s * 2.0; }
        double secondsAt (double b) const override  { return b * 0.5; }
        Bar barAt (double b) const override  { return { (int) (b / 4.0), std::floor (b / 4.0) * 4.0, 4.0 }; }
    };

    // Counts how often the effect is run over the preview.
    struct CountingPreviewer : plugins::EffectPreviewer
    {
        explicit CountingPreviewer (int& r) : runs (r) {}
        void prepare (double, int, std::span<const float>) override  { ++runs; }
        float process (std::span<const float>, float*, float*, const float*, int, double) override  { return 0.0f; }
        int& runs;
    };
}

TEST_CASE ("Foresight's render of the song waits while it is not wanted", "[sync][preview][foresight-idle]")
{
    auto song = model::buildDemoSong();
    auto chain = song.getGenerators().front().getEffectChain();
    auto before = chain.addEffect ("compressor", nullptr, nullptr);
    auto watched = chain.addEffect ("compressor", nullptr, nullptr);
    sync::storeMadeUpPluginStates (song);
    // Something the watched effect hears.
    const auto edit = [&before] (float threshold) { before.getInternalState().setProperty ("threshold", threshold, nullptr); };
    edit (0.5f);

    auto playhead = 0.0;
    app::EffectPreviewSource source ({ song.state, [&playhead] { return playhead; }, watched.getId(), {},
                                       plugins::EffectPreviewKind::dynamics, nullptr, nullptr });
    REQUIRE (pumpUntil ([&] { return source.getGeneration() == 1; }));
    const auto first = source.getSignals();
    REQUIRE (first != nullptr);

    SECTION ("an edit meanwhile is rendered once it is wanted again")
    {
        source.setWanted (false);
        edit (0.1f);
        playhead = 4.0;
        pump (longerThanSettling);
        CHECK (source.getGeneration() == 1);
        CHECK (source.getStatus().isEmpty());

        source.setWanted (true);
        CHECK (pumpUntil ([&] { return source.getGeneration() == 2; }));
    }

    SECTION ("with nothing changed the render it had stands")
    {
        source.setWanted (false);
        pump (longerThanSettling);
        source.setWanted (true);
        pump (longerThanSettling);
        CHECK (source.getGeneration() == 1);
        CHECK (source.getSignals() == first);

        // And with an edit taken back while nobody looked.
        source.setWanted (false);
        edit (0.1f);
        edit (0.5f);
        source.setWanted (true);
        pump (longerThanSettling);
        CHECK (source.getGeneration() == 1);
    }

    SECTION ("one under way is stopped, and made again")
    {
        edit (0.1f);
        REQUIRE (pumpUntil ([&] { return source.getStatus().isNotEmpty() || source.getGeneration() == 2; }));
        REQUIRE (source.getGeneration() == 1);
        source.setWanted (false);
        CHECK (source.getStatus().isEmpty());
        pump (longerThanSettling);
        CHECK (source.getGeneration() == 1);

        source.setWanted (true);
        CHECK (pumpUntil ([&] { return source.getGeneration() == 2; }));
    }
}

TEST_CASE ("A dynamics picture runs its effect only while Foresight is on and its window seen", "[preview][foresight-idle]")
{
    const auto feed = std::make_shared<Feed>();
    auto runs = 0;
    auto knob = 0.0f;
    auto picture = std::make_unique<app::DynamicsPreviewGraph> ([&knob] { return std::vector<float> { knob }; }, feed,
                                                                std::make_unique<CountingPreviewer> (runs));
    auto* graph = picture.get();
    app::PreviewedGraph strip (std::move (picture), feed, plugins::EffectPreviewKind::dynamics);
    strip.setHeights (200, 0);
    strip.onWorking = [graph] (bool working) { graph->setWorking (working); };
    auto seen = true;
    strip.setOn (true);
    strip.followWindow ([&seen] { return seen; });
    strip.setSize (500, strip.getWantedHeight());

    // A knob turned and a half bar passed, which are what it works out again for.
    const auto disturb = [&]
    {
        knob += 1.0f;
        feed->playhead += 1.0;
    };

    // Four times, with time for a tick after each.
    const auto disturbUnseen = [&]
    {
        for (int i = 0; i < 4; ++i)
        {
            disturb();
            pump (80);
        }
    };

    for (int i = 0; i < 4; ++i)
    {
        const auto before = runs;
        disturb();
        REQUIRE (pumpUntil ([&] { return runs > before; }));
    }

    CHECK (feed->wanted);

    SECTION ("off")
    {
        strip.setOn (false);
        runs = 0;
        disturbUnseen();
        CHECK (runs == 0);
        CHECK_FALSE (feed->wanted);

        strip.setOn (true);
        CHECK (runs > 0);   // at once
        CHECK (feed->wanted);
    }

    SECTION ("out of sight")
    {
        seen = false;
        REQUIRE (pumpUntil ([&] { return ! feed->wanted; }));
        runs = 0;
        disturbUnseen();
        CHECK (runs == 0);

        // Off meanwhile, it stays so when the window is back.
        strip.setOn (false);
        seen = true;
        pump (300);
        CHECK (runs == 0);
        CHECK_FALSE (feed->wanted);

        strip.setOn (true);
        CHECK (runs > 0);
        seen = false;
        REQUIRE (pumpUntil ([&] { return ! feed->wanted; }));
        runs = 0;
        seen = true;
        knob += 1.0f;
        CHECK (pumpUntil ([&] { return feed->wanted && runs > 0; }));
    }
}

TEST_CASE ("An EQ's spectrogram is left alone while its window is out of sight", "[eq-graph][foresight-idle]")
{
    const auto feed = std::make_shared<Feed>();
    auto runs = 0;
    auto knob = 0.0f;
    app::EqualiserSettings settings;
    settings.values = [&knob] { return std::vector<float> { knob }; };
    app::EqualiserGraph graph (std::move (settings));
    graph.setSpectrogram (std::make_unique<app::SpectrogramPreview> (feed, std::make_unique<CountingPreviewer> (runs)));
    REQUIRE (runs > 0);

    graph.setWorking (false);
    runs = 0;
    for (int i = 0; i < 4; ++i)
    {
        knob += 1.0f;
        pump (80);
    }
    CHECK (runs == 0);

    graph.setWorking (true);
    CHECK (runs > 0);
}
