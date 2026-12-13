// The look-ahead preview (carve-core/docs/README.md, stage 4 item 14): when it
// renders again, and what it renders for an effect of the demo song.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "kernels/compressor/Compressor.h"
#include "kernels/effects/Equaliser.h"
#include "model/DemoSong.h"
#include "plugins/EffectTypes.h"
#include "sync/CoreRender.h"
#include "sync/ModelInstances.h"

using namespace carve;

namespace
{
    struct Fixture
    {
        model::Song song = model::buildDemoSong();
        model::Generator generator = song.getGenerators().front();
        model::Effect compressor = generator.getEffectChain().addEffect ("compressor", nullptr, nullptr);
        model::Effect eq = generator.getEffectChain().addEffect ("4bandEq", nullptr, nullptr);

        Fixture()  { sync::storeMadeUpPluginStates (song); }
    };

    double rms (const std::vector<float>& x)
    {
        double sum = 0.0;
        for (auto s : x)
            sum += (double) s * s;
        return std::sqrt (sum / (double) std::max<size_t> (1, x.size()));
    }
}

TEST_CASE ("A preview renders again only when what the effect hears changes", "[sync][preview]")
{
    Fixture f;
    const auto key = [&f] (const juce::String& overlay = {})
    { return sync::effectPreviewKey (f.song.state, f.eq.getId(), overlay); };
    const auto before = key();

    SECTION ("its own knobs and its bypass do not")
    {
        f.eq.getInternalState().setProperty (
            kernels::effects::Equaliser::parameters[kernels::effects::Equaliser::lowGain].property, 6.0f, nullptr);
        f.eq.setEnabled (false, nullptr);
        CHECK (key() == before);
    }

    SECTION ("an effect before it does")
    {
        f.compressor.getInternalState().setProperty (
            kernels::compressor::Compressor::parameters[kernels::compressor::Compressor::threshold].property, 0.1f, nullptr);
        CHECK (key() != before);
    }

    SECTION ("the track shown beside it does")
    {
        CHECK (key (f.song.getGenerators().back().getId()) != before);
    }
}

TEST_CASE ("A preview hears what plays into the effect", "[sync][preview]")
{
    Fixture f;
    const auto overlay = f.song.getGenerators().back().getId();
    juce::String error;
    auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), overlay, error);
    REQUIRE (preview != nullptr);
    const auto signals = preview->run (error);
    INFO (error.toStdString());
    REQUIRE (signals.has_value());
    CHECK (juce::exactlyEqual (signals->sampleRate, sync::CorePreview::sampleRate));
    CHECK (rms (signals->input) > 1.0e-4);
    CHECK (signals->overlay.size() == signals->input.size());

    // The compressor, with its threshold low, pulls the level down.
    const auto* row = plugins::findEffectDescriptor ("compressor");
    REQUIRE (row != nullptr);
    REQUIRE (row->makePreviewer != nullptr);
    auto previewer = row->makePreviewer();
    std::vector<float> values;
    for (const auto& p : kernels::compressor::Compressor::parameters)
        values.push_back (p.defaultValue);
    values[kernels::compressor::Compressor::threshold] = 0.05f;
    const auto length = (std::int64_t) signals->input.size();
    const auto dynamics = plugins::previewDynamics (*previewer, values, signals->sampleRate, signals->input, {},
                                                    0, length, 0, 256);
    REQUIRE (! dynamics.reductionDb.empty());
    CHECK (*std::max_element (dynamics.reductionDb.begin(), dynamics.reductionDb.end()) > 3.0f);
}
