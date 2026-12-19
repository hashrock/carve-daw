// The preview of the song ahead, Foresight (carve-core/docs/README.md, stage 4 item 14): when it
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
    { return sync::effectPreviewKey (f.song.state, f.eq.getId(), overlay, std::nullopt); };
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
    auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), overlay, std::nullopt, error);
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

TEST_CASE ("On a sidechain a preview ducks as the song does, whatever is shown beside it", "[sync][preview]")
{
    using K = kernels::compressor::Compressor;
    auto song = model::Song::create ("Duck");
    auto kick = song.addGenerator ("Kick", model::Generator::gabberKickType, nullptr);
    auto kickPattern = kick.createPattern (nullptr, 4.0);
    for (int beat = 0; beat < 4; ++beat)
        kickPattern.addNote (beat, 0.5, 36, 110, nullptr);
    auto bass = song.addGenerator ("Bass", "internal-synth", nullptr);
    auto bassPattern = bass.createPattern (nullptr, 4.0);
    bassPattern.addNote (0.0, 4.0, 36, 100, nullptr);
    for (int bar = 0; bar < 2; ++bar)
    {
        song.getPlaylist().addClip (kick, kickPattern, bar * 4.0, nullptr);
        song.getPlaylist().addClip (bass, bassPattern, bar * 4.0, nullptr);
    }
    auto compressor = bass.getEffectChain().addEffect ("compressor", nullptr, nullptr);
    // What comes out of the compressor in the song is what this one hears.
    auto after = bass.getEffectChain().addEffect ("4bandEq", nullptr, nullptr);
    sync::storeMadeUpPluginStates (song);
    const auto key = [&] { return sync::effectPreviewKey (song.state, compressor.getId(), {}, std::nullopt); };
    const auto unchained = key();
    compressor.setSidechainSourceId (kick.getId(), nullptr);
    CHECK (key() != unchained);   // chosen with the window open, it renders again

    std::vector<float> values;
    for (const auto& p : K::parameters)
        values.push_back (p.defaultValue);
    values[K::threshold] = 0.1f;
    values[K::ratio] = 0.25f;
    values[K::attack] = 5.0f;
    for (size_t i = 0; i < values.size(); ++i)
        compressor.getInternalState().setProperty (K::parameters[i].property, values[i], nullptr);

    const auto render = [&song] (const juce::String& effect, const juce::String& overlay)
    {
        juce::String error;
        auto preview = sync::CorePreview::prepare (song, effect, overlay, std::nullopt, error);
        INFO (error.toStdString());
        REQUIRE (preview != nullptr);
        auto signals = preview->run (error);
        REQUIRE (signals.has_value());
        return *signals;
    };
    const auto out = render (after.getId(), {});
    CHECK (out.sidechain.empty());

    for (const auto& overlay : { juce::String(), kick.getId(), bass.getId() })
    {
        const auto in = render (compressor.getId(), overlay);
        REQUIRE (in.sidechain.size() == in.input.size());
        auto previewer = plugins::findEffectDescriptor ("compressor")->makePreviewer();
        const auto shown = plugins::previewDynamics (*previewer, values, in.sampleRate, in.input, in.sidechain,
                                                     0, (std::int64_t) in.input.size(), 0, 32);
        // 10 ms at a time from the second beat to the sixth.
        constexpr size_t steps = 10, block = steps * 32;
        double worst = 0.0, deepest = 0.0;
        for (size_t at = 16000; at + block <= 96000; at += block)
        {
            const auto level = [at] (const std::vector<float>& x)
            { return 20.0 * std::log10 (std::max (1.0e-9, rms ({ x.begin() + (std::ptrdiff_t) at, x.begin() + (std::ptrdiff_t) (at + block) }))); };
            double reduction = 0.0;
            for (size_t i = at / 32; i < at / 32 + steps; ++i)
                reduction += shown.reductionDb[i] / (double) steps;
            const auto heard = level (in.input) - level (out.input);
            deepest = std::max (deepest, heard);
            worst = std::max (worst, std::abs (heard - reduction));
        }
        CHECK (deepest > 6.0);
        CHECK (worst < 0.5);
    }
}

TEST_CASE ("In Pattern mode a preview hears the auditioned pattern, as playback does", "[sync][preview]")
{
    // A pattern being worked on that is nowhere on the playlist: Pattern mode
    // plays it, so the compressor's window must show it, not the empty song.
    auto song = model::Song::create ("Pattern");
    auto generator = song.addGenerator ("Kick", model::Generator::gabberKickType, nullptr);
    auto pattern = generator.createPattern (nullptr, 4.0);
    pattern.addNote (0.0, 1.0, 48, 127, nullptr);
    pattern.addNote (2.0, 1.0, 48, 127, nullptr);
    auto compressor = generator.getEffectChain().addEffect ("compressor", nullptr, nullptr);
    sync::storeMadeUpPluginStates (song);
    const sync::Audition audition { { { generator.getId(), pattern.getId() } } };

    const auto heard = [&] (const std::optional<sync::Audition>& listening)
    {
        juce::String error;
        auto preview = sync::CorePreview::prepare (song, compressor.getId(), {}, listening, error);
        REQUIRE (preview != nullptr);
        const auto signals = preview->run (error, 0.0, 2.0);
        INFO (error.toStdString());
        REQUIRE (signals.has_value());
        return rms (signals->input);
    };

    CHECK (heard (std::nullopt) < 1.0e-6);   // the playlist: nothing on it
    CHECK (heard (audition) > 1.0e-3);

    // Picking another pattern changes what it hears though the song stays.
    const auto key = [&] (const std::optional<sync::Audition>& listening)
    { return sync::effectPreviewKey (song.state, compressor.getId(), {}, listening); };
    const auto other = generator.createPattern (nullptr, 4.0);
    CHECK (key (audition) != key (std::nullopt));
    CHECK (key (audition) != key (sync::Audition { { { generator.getId(), other.getId() } } }));
    CHECK (key (audition) == key (audition));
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
        auto preview = sync::CorePreview::prepare (song, effect.getId(), {}, std::nullopt, error);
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
        auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), {}, std::nullopt, error);
        REQUIRE (preview != nullptr);
        const auto signals = preview->run (error, 2.0, 5.0);
        INFO (error.toStdString());
        REQUIRE (signals.has_value());
        CHECK (signals->start == (std::int64_t) (2.0 * sync::CorePreview::sampleRate));
        CHECK (signals->input.size() == (size_t) (3.0 * sync::CorePreview::sampleRate));
    }
    {
        auto preview = sync::CorePreview::prepare (f.song, f.compressor.getId(), {}, std::nullopt, error);
        REQUIRE (preview != nullptr);
        std::atomic<std::int32_t> cancel { 1 };
        CHECK (! preview->run (error, 0.0, 0.0, &cancel).has_value());
        CHECK (error == "cancelled");
    }
}

TEST_CASE ("A preview made off the message thread", "[sync][preview]")
{
    Fixture f;
    const auto request = sync::CorePreview::request (f.song, f.eq.getId(), {}, std::nullopt);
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

    const auto request = sync::CorePreview::request (song, effect.getId(), {}, std::nullopt);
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

namespace
{
    // A song's beats at one tempo and one bar length.
    struct SteadyGrid final : plugins::BeatGrid
    {
        double bpm = 120.0, beatsPerBar = 4.0;

        double beatAt (double seconds) const override  { return seconds * bpm / 60.0; }
        double secondsAt (double beat) const override  { return beat * 60.0 / bpm; }
        Bar barAt (double beat) const override
        {
            const auto bar = std::floor (beat / beatsPerBar);
            return { (int) bar, bar * beatsPerBar, beatsPerBar };
        }
    };

    bool near (double a, double b)  { return std::abs (a - b) < 1.0e-9; }
}

TEST_CASE ("A dynamics preview shows the half bar at the playhead, a 32nd early", "[sync][preview]")
{
    SteadyGrid grid;   // a beat is half a second
    const auto lead = 0.125 * 0.5;

    SECTION ("from the downbeat, a kick there just inside the left edge")
    {
        const auto w = plugins::dynamicsWindowAt (grid, 2.1);
        CHECK (near (w.fromSeconds, 2.0 - lead));
        CHECK (near (w.toSeconds, 3.0 - lead));
        CHECK (near (w.fromBeat, 4.0 - 0.125));
        CHECK (near (w.toBeat, 6.0 - 0.125));
    }

    SECTION ("it stands while the playhead crosses it, then jumps a half bar")
    {
        CHECK (near (plugins::dynamicsWindowAt (grid, 2.9).fromSeconds, 2.0 - lead));
        CHECK (near (plugins::dynamicsWindowAt (grid, 3.0 - lead).fromSeconds, 3.0 - lead));
        CHECK (near (plugins::dynamicsWindowAt (grid, 3.9).toSeconds, 4.0 - lead));
    }

    SECTION ("at the song's start it begins a little before it")
    {
        const auto w = plugins::dynamicsWindowAt (grid, 0.0);
        CHECK (near (w.fromSeconds, -lead));
        CHECK (near (w.toSeconds, 1.0 - lead));
    }

    SECTION ("a bar of three beats splits on its middle")
    {
        grid.beatsPerBar = 3.0;
        const auto w = plugins::dynamicsWindowAt (grid, 0.8);   // beat 1.6
        CHECK (near (w.fromBeat, 1.5 - 0.125));
        CHECK (near (w.toBeat, 3.0 - 0.125));
    }

    SECTION ("faster, a shorter window")
    {
        grid.bpm = 180.0;
        const auto w = plugins::dynamicsWindowAt (grid, 0.1);
        CHECK (near (w.toSeconds - w.fromSeconds, 2.0 * 60.0 / 180.0));
    }
}

TEST_CASE ("A looping preview holds the loop's start when the playhead nears its end", "[sync][preview]")
{
    // As the app's source has it for a dynamics graph: the half bar with
    // its warm-up, and a render reaching a little either side of that.
    SteadyGrid grid;   // a half bar is a second
    const auto neededAt = [&grid] (double playhead)
    {
        const auto w = plugins::dynamicsWindowAt (grid, playhead);
        return plugins::PreviewSpan { std::max (0.0, w.fromSeconds - plugins::dynamicsWarmUpSeconds), w.toSeconds + 1.0 };
    };
    const auto renderedAt = [&grid] (double playhead)
    {
        const auto w = plugins::dynamicsWindowAt (grid, playhead);
        return plugins::PreviewSpan { std::max (0.0, w.fromSeconds - plugins::dynamicsWarmUpSeconds - 1.0), w.toSeconds + 3.0 };
    };

    const plugins::PreviewSpan loop { 8.0, 16.0 };   // bars 5 to 8

    SECTION ("a render made at any point of the loop holds every point the playhead reaches in it, the wrap included")
    {
        for (double at = loop.from; at <= loop.to; at += 0.01)
        {
            const auto render = plugins::previewSpanLooping (renderedAt, at, loop);
            for (const auto next : { loop.from, loop.from + 0.01, loop.to - 0.07, loop.to - 0.01, loop.to })
                CHECK (plugins::previewSpanLooping (neededAt, next, loop).within (render));
            CHECK (neededAt (at).within (render));
        }
    }

    SECTION ("without the loop, a render near the end does not reach back to the start")
    {
        const auto render = plugins::previewSpanLooping (renderedAt, 15.9, {});
        CHECK_FALSE (neededAt (loop.from).within (render));
    }

    SECTION ("a loop too long to render whole keeps to the playhead's own span")
    {
        const plugins::PreviewSpan longLoop { 0.0, plugins::previewLoopSecondsMax + 1.0 };
        const auto render = plugins::previewSpanLooping (renderedAt, 20.0, longLoop);
        CHECK (near (render.from, renderedAt (20.0).from));
        CHECK (near (render.to, renderedAt (20.0).to));
    }

    SECTION ("a playhead outside the loop keeps to its own span")
    {
        const auto render = plugins::previewSpanLooping (renderedAt, 2.0, loop);
        CHECK (near (render.to, renderedAt (2.0).to));
    }
}

TEST_CASE ("A dynamics preview resolves an attack in milliseconds", "[sync][preview]")
{
    // Silence, then a loud tone from 100 ms: the compressor with a 10 ms
    // attack pulls down over the first several steps, not in one.
    constexpr double rate = sync::CorePreview::sampleRate;
    std::vector<float> input ((size_t) (0.3 * rate), 0.0f);
    const auto onset = (size_t) (0.1 * rate);
    for (auto i = onset; i < input.size(); ++i)
        input[i] = 0.9f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * (double) i / rate);

    const auto* row = plugins::findEffectDescriptor ("compressor");
    REQUIRE (row != nullptr);
    auto previewer = row->makePreviewer();
    std::vector<float> values;
    for (const auto& p : kernels::compressor::Compressor::parameters)
        values.push_back (p.defaultValue);
    values[kernels::compressor::Compressor::threshold] = 0.05f;
    values[kernels::compressor::Compressor::attack] = 10.0f;

    const auto step = (int) std::lround (plugins::dynamicsStepSeconds * rate);
    const auto dynamics = plugins::previewDynamics (*previewer, values, rate, input, {}, 0, (std::int64_t) input.size(), 0, step);
    REQUIRE (dynamics.reductionDb.size() == input.size() / (size_t) step);

    const auto first = onset / (size_t) step;
    CHECK (dynamics.reductionDb[first - 1] < 0.01f);
    CHECK (dynamics.inputDb[first] > -3.0f);   // the onset, in its own millisecond
    const auto most = *std::max_element (dynamics.reductionDb.begin(), dynamics.reductionDb.end());
    REQUIRE (most > 6.0f);
    // A few milliseconds in, it is on its way but not there yet.
    CHECK (dynamics.reductionDb[first + 2] > 0.5f);
    CHECK (dynamics.reductionDb[first + 2] < 0.8f * most);
}

TEST_CASE ("An EQ's spectrogram shows the bar at the playhead, a 32nd early", "[sync][preview]")
{
    SteadyGrid grid;   // a bar is two seconds
    const auto lead = 0.125 * 0.5;

    const auto w = plugins::beatWindowAt (grid, 2.1, 1);
    CHECK (near (w.fromSeconds, 2.0 - lead));
    CHECK (near (w.toSeconds, 4.0 - lead));
    // It stands across the bar and jumps at the next one's early start.
    CHECK (near (plugins::beatWindowAt (grid, 3.95, 1).fromSeconds, 4.0 - lead));
    CHECK (near (plugins::beatWindowAt (grid, 3.93, 1).fromSeconds, 2.0 - lead));
    grid.beatsPerBar = 3.0;
    CHECK (near (plugins::beatWindowAt (grid, 0.8, 1).toBeat, 3.0 - 0.125));
}

TEST_CASE ("An EQ's spectrogram puts a tone in its bin and its frames, and the EQ over it", "[sync][preview]")
{
    // Silence for a second, then a 60 Hz tone and a 2 kHz one.
    constexpr double rate = sync::CorePreview::sampleRate;
    constexpr int numBins = 2048;
    std::vector<float> input ((size_t) (2.0 * rate), 0.0f);
    for (auto i = (size_t) rate; i < input.size(); ++i)
    {
        const auto t = (double) i / rate;
        input[i] = (float) (0.4 * std::sin (2.0 * juce::MathConstants<double>::pi * 60.0 * t)
                            + 0.4 * std::sin (2.0 * juce::MathConstants<double>::pi * 2000.0 * t));
    }

    const auto binHz = rate / (2.0 * numBins);
    const auto low = (int) std::lround (60.0 / binHz), high = (int) std::lround (2000.0 / binHz);
    const auto s = plugins::spectrogram (input, 0, (std::int64_t) input.size(), 16, 4096, numBins);
    REQUIRE (s.frames == 16);
    REQUIRE (s.power.size() == (size_t) 16 * numBins);
    const auto db = [&s] (const plugins::Spectrogram& x, int frame, int bin)
    { return 10.0 * std::log10 (std::max (1.0e-12f, x.power[(size_t) frame * (size_t) s.numBins + (size_t) bin])); };

    // The first frames are silent, the last hold both tones near their level
    // (a 0.4 sine is -8 dB), and the loudest bin of a late frame is the tone's.
    CHECK (db (s, 2, low) < -100.0);
    CHECK (db (s, 14, low) > -12.0);
    CHECK (db (s, 14, high) > -12.0);
    const auto* row = s.power.data() + (size_t) 14 * numBins + 200;
    CHECK (std::max_element (row, row + numBins - 200) - row + 200 == high);

    // The EQ's low shelf cut 18 dB from 200 Hz down: the spectrogram after it
    // is about that much quieter at 60 Hz and as loud at 2 kHz.
    const auto* eq = plugins::findEffectDescriptor ("4bandEq");
    REQUIRE (eq != nullptr);
    auto previewer = eq->makePreviewer();
    std::vector<float> values;
    for (const auto& p : kernels::effects::Equaliser::parameters)
        values.push_back (p.defaultValue);
    values[kernels::effects::Equaliser::lowFreq] = 200.0f;
    values[kernels::effects::Equaliser::lowGain] = -18.0f;
    const auto out = plugins::previewOutput (*previewer, values, rate, input, {}, 0, (std::int64_t) input.size(), 0);
    const auto after = plugins::spectrogram (out, 0, (std::int64_t) out.size(), 16, 4096, numBins);
    const auto cut = kernels::effects::Equaliser::responseDb (values, rate, 62.5f);
    REQUIRE (cut < -12.0f);
    CHECK (std::abs (db (after, 14, low) - db (s, 14, low) - cut) < 1.5);
    CHECK (std::abs (db (after, 14, high) - db (s, 14, high)) < 1.5);
}
