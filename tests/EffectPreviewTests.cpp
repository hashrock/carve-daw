// The look-ahead preview (carve-core/docs/README.md, stage 4 item 14): when it
// renders again, and what it renders for an effect of the demo song.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <thread>
#include <vector>

#include "kernels/compressor/Compressor.h"
#include "kernels/effects/Equaliser.h"
#include "model/DemoSong.h"
#include "plugins/EffectTypes.h"
#include "plugins/SoundFontKernel.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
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


namespace
{
    // A song of one generator of `type` playing note 48 at the start, with
    // a compressor to preview; `setUp` gives the generator what it plays.
    template <typename SetUp>
    std::pair<model::Song, model::Effect> oneNote (const char* type, SetUp&& setUp)
    {
        auto song = model::Song::create ("Pitch");
        auto generator = song.addGenerator ("One", type, nullptr);
        setUp (generator);
        auto pattern = generator.createPattern (nullptr, 4.0);
        pattern.addNote (0.0, 1.0, 48, 127, nullptr);
        song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
        auto effect = generator.getEffectChain().addEffect ("compressor", nullptr, nullptr);
        sync::storeMadeUpPluginStates (song);
        return { song, effect };
    }

    // How often it crosses zero over [30, 230) ms: its pitch, near enough.
    int crossings (const float* x, size_t length, double rate)
    {
        int count = 0;
        for (auto i = (size_t) (0.03 * rate) + 1; i < std::min (length, (size_t) (0.23 * rate)); ++i)
            if ((x[i - 1] < 0.0f) != (x[i] < 0.0f))
                ++count;
        return count;
    }

    // The preview, with what the app keeps for playback made at the
    // device's rate (48 kHz), against a render of the song at the preview's.
    void checkPitch (const model::Song& song, const model::Effect& effect)
    {
        sync::fillLiveShared (song, nullptr, 48000.0);
        juce::String error;
        auto preview = sync::CorePreview::prepare (song, effect.getId(), {}, error);
        REQUIRE (preview != nullptr);
        const auto signals = preview->run (error);
        INFO (error.toStdString());
        REQUIRE (signals.has_value());
        const auto full = sync::renderWithCore (song, sync::CorePreview::sampleRate, 1.0, error);
        REQUIRE (full.has_value());

        const auto heard = crossings (signals->input.data(), signals->input.size(), signals->sampleRate);
        const auto played = crossings (full->audio.getReadPointer (0), (size_t) full->audio.getNumSamples(),
                                       sync::CorePreview::sampleRate);
        INFO ("preview " << heard << " crossings, render " << played);
        CHECK (played > 10);
        CHECK (std::abs (heard - played) <= std::max (2, played / 50));
    }
}

TEST_CASE ("A preview plays a Kick Designer and an SF2 at their pitch", "[sync][preview]")
{
    SECTION ("Kick Designer")
    {
        const auto [song, effect] = oneNote (model::Generator::gabberKickType, [] (model::Generator&) {});
        checkPitch (song, effect);
    }
   #ifdef CARVE_TEST_SOUNDFONT
    SECTION ("SF2")
    {
        const auto [song, effect] = oneNote (model::Generator::soundFontType, [] (model::Generator& g)
                                             { g.setSoundFontFile (juce::File (CARVE_TEST_SOUNDFONT), nullptr); });
        checkPitch (song, effect);
    }
   #endif
}

TEST_CASE ("A preview renders a window, and stops when told", "[sync][preview]")
{
    Fixture f;
    juce::String error;
    {
        auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), {}, error);
        REQUIRE (preview != nullptr);
        const auto signals = preview->run (error, 2.0, 5.0);
        INFO (error.toStdString());
        REQUIRE (signals.has_value());
        CHECK (signals->start == (std::int64_t) (2.0 * sync::CorePreview::sampleRate));
        CHECK (signals->input.size() == (size_t) (3.0 * sync::CorePreview::sampleRate));
    }
    {
        auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), {}, error);
        REQUIRE (preview != nullptr);
        std::atomic<std::int32_t> cancel { 1 };
        CHECK (! preview->run (error, 0.0, 0.0, &cancel).has_value());
        CHECK (error == "cancelled");
    }
}

TEST_CASE ("A preview made off the message thread", "[sync][preview]")
{
    Fixture f;
    const auto request = sync::CorePreview::request (f.song, f.eq.getId(), {});
    std::optional<sync::CorePreview::Signals> signals;
    juce::String error;
    auto worker = std::thread ([&]
    {
        if (auto preview = sync::CorePreview::prepare (request, error))
            signals = preview->run (error, 0.0, 4.0);
    });
    worker.join();
    INFO (error.toStdString());
    REQUIRE (signals.has_value());
    CHECK (rms (signals->input) > 1.0e-4);
}

#ifdef CARVE_TEST_SOUNDFONT
TEST_CASE ("An SF2 sound changed while a preview renders leaves the preview alone", "[sync][preview]")
{
    // The preview plays the song as it was asked for, with instruments of
    // its own; the sync, meanwhile, hands playback's SF2 player new sounds.
    // None of them may reach the preview's player, nor its playback's.
    auto [song, effect] = oneNote (model::Generator::soundFontType, [] (model::Generator& g)
                                   { g.setSoundFontFile (juce::File (CARVE_TEST_SOUNDFONT), nullptr); });
    auto generator = song.getGenerators().front();
    const auto font = plugins::soundfont::Font::load (juce::File (CARVE_TEST_SOUNDFONT));
    REQUIRE (font != nullptr);
    REQUIRE (font->presets.size() >= 2);
    generator.setSoundFontPreset (font->presets[0].bank, font->presets[0].program, nullptr);
    sync::fillLiveShared (song, nullptr, 48000.0);

    const auto request = sync::CorePreview::request (song, effect.getId(), {});
    const auto render = [&request]
    {
        juce::String error;
        std::optional<sync::CorePreview::Signals> signals;
        if (auto preview = sync::CorePreview::prepare (request, error))
            signals = preview->run (error, 0.0, 2.0);
        INFO (error.toStdString());
        REQUIRE (signals.has_value());
        return signals->input;
    };
    const auto alone = render();
    REQUIRE (rms (alone) > 1.0e-4);

    std::atomic<bool> done { false };
    std::vector<std::vector<float>> heard;
    auto worker = std::thread ([&]
    {
        for (int i = 0; i < 8; ++i)
        {
            juce::String error;
            if (auto preview = sync::CorePreview::prepare (request, error))
                if (auto signals = preview->run (error, 0.0, 2.0))
                    heard.push_back (std::move (signals->input));
        }
        done = true;
    });
    for (int i = 0; ! done; ++i)
    {
        const auto& preset = font->presets[(size_t) (i % 2 + 1) % font->presets.size()];
        generator.setSoundFontPreset (preset.bank, preset.program, nullptr);
        sync::fillLiveShared (song, nullptr, 48000.0 + (i % 3));
    }
    worker.join();

    REQUIRE (heard.size() == 8);
    for (const auto& h : heard)
        CHECK (h == alone);
}
#endif
