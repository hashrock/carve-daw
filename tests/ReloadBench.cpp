#include "ReloadBench.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <vector>

#include "plugins/CorePlugin.h"
#include "sync/CoreRender.h"
#include "sync/CoreSong.h"
#include "sync/ModelInstances.h"
#include "sync/LiveSync.h"
#include "sync/SongPlugins.h"
#include "ManualAudioDevice.h"
#include "NativeEffectsCheck.h"

namespace carve::test
{

namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    void pump (int ms)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
    }

    // Native effect types, cycled through the chains.
    constexpr const char* effectTypes[] = {
        "carveEq", "carveSaturation", "carveDelay", "carveCompressor", "carveFilter", "carveChorus",
        "carvePhaser", "carveBitcrusher", "carveDistortion", "carveStereoImager", "carveReverb", "carveLimiter",
    };

    // Two of the plugin's parameters automated with a few points each.
    void automate (model::Generator& generator, const juce::String& target, const juce::String& type, int salt)
    {
        const auto parameters = plugins::corePluginParameters (type);
        for (size_t p = 0; p < parameters.size() && p < 2; ++p)
        {
            const auto& info = parameters[(p + (size_t) salt) % parameters.size()];
            auto lane = generator.addAutomationLane (target, info.id, nullptr);
            for (int i = 0; i < 16; ++i)
                lane.addPoint (i * 16.0 + (double) p, info.start + (float) ((i * 7 + salt) % 10) / 10.0f * (info.end - info.start),
                               nullptr)
                    .setCurve (i % 3 == 0 ? 0.4f : 0.0f, nullptr);
        }
    }
}

model::Song buildLargeSong()
{
    auto song = buildNativeInstrumentsStressSong (true);
    auto group = song.addGroup ("Bus", nullptr);
    auto ret = song.addReturn ("Space", nullptr);
    for (const auto* type : { "carveOvertop", "carveBusCompressor" })
        group.getEffectChain().addEffect (type, nullptr, nullptr);
    for (const auto* type : { "carveReverb", "carveDelay" })
        ret.getEffectChain().addEffect (type, nullptr, nullptr);
    for (const auto* type : { "carveEq", "carveBusCompressor", "carveLimiter" })
        song.getMasterBus().getEffectChain().addEffect (type, nullptr, nullptr);

    int salt = 0;
    auto originals = song.getGenerators();
    for (size_t g = 0; g < originals.size(); ++g)
    {
        auto& generator = originals[g];
        for (int e = 0; e < 3; ++e)
        {
            const auto* type = effectTypes[(g * 3 + (size_t) e) % std::size (effectTypes)];
            auto effect = generator.getEffectChain().addEffect (type, nullptr, nullptr);
            automate (generator, effect.getId(), type, salt++);
        }
        for (const auto* target : { model::AutomationLane::volumeTarget, model::AutomationLane::panTarget })
        {
            auto lane = generator.addAutomationLane (target, {}, nullptr);
            for (int i = 0; i < 8; ++i)
                lane.addPoint (i * 32.0, (float) ((i * 3 + (int) g) % 8) / 8.0f, nullptr);
        }
        // A dense pattern of sixteenths, placed over the whole arrangement.
        auto dense = generator.addPattern ("Dense", 16.0, nullptr);
        for (int n = 0; n < 64; ++n)
            dense.addNote (n * 0.25, 0.2, 48 + (n * 5 + (int) g) % 24, 60 + n % 60, nullptr);
        for (int bar = 0; bar < 16; ++bar)
            song.getPlaylist().addClip (generator, dense, 16.0 + bar * 16.0, model::ClipPlacement(), nullptr);
        if (g % 3 == 0)
            generator.setGroupId (group.getId(), nullptr);
        generator.setSendGain (ret.getId(), -12.0f, nullptr);
    }
    for (int copy = 0; copy < 3; ++copy)
        for (const auto& generator : originals)
            song.duplicateGenerator (generator, nullptr);
    return song;
}

int runReloadBench (const juce::File& file)
{
    std::optional<model::Song> loaded;
    if (file != juce::File())
    {
        loaded = model::Song::loadFromFile (file);
        if (! loaded)
        {
            std::cerr << "Could not read " << file.getFullPathName() << "\n";
            return 1;
        }
    }
    model::Song song (loaded ? loaded->state : buildLargeSong().state);
    // CARVE_BENCH_WRITE=<file.carve>: the song as well, for another build to play.
    if (auto* write = std::getenv ("CARVE_BENCH_WRITE"))
        song.saveToFile (juce::File (juce::String::fromUTF8 (write)));

    ManualAudioDevices rig (sampleRate, blockSize);
    sync::LiveSync liveSync (song);
    liveSync.setSampleRate (sampleRate);
    pump (20);
    juce::String error;
    auto playback = sync::CorePlayback::start (rig.getDeviceManager(), error);
    if (playback == nullptr)
    {
        std::cerr << "carve-core playback did not start: " << error << "\n";
        return 1;
    }
    const auto loading = juce::Time::getMillisecondCounterHiRes();
    if (! playback->load (song, error))
    {
        std::cerr << "The song did not load: " << error << "\n";
        return 1;
    }
    const auto firstLoad = juce::Time::getMillisecondCounterHiRes() - loading;
    sync::waitForVoiceRenders (song, 120000);
    playback->play();
    juce::AudioBuffer<float> audio (2, blockSize);
    auto playSome = [&]
    {
        for (int b = 0; b < 8; ++b)
        {
            audio.clear();
            rig.process (audio);
        }
        pump (1);
    };
    playSome();

    int notes = 0, clips = 0;
    for (const auto& generator : song.getGenerators())
        for (const auto& pattern : generator.getPatterns())
            notes += (int) pattern.getNotes().size();
    clips = (int) song.getPlaylist().getClips().size();
    std::cout << "song: " << song.getGenerators().size() << " generators, " << notes << " notes in patterns, " << clips
              << " clips; first load " << juce::String (firstLoad, 1) << " ms\n";
    {
        juce::StringArray skipped;
        sync::ModelInstances instances (song);
        const auto text = juce::JSON::toString (sync::coreSongJson (sync::coreSongOf (song, sampleRate, {}, instances, skipped)), true);
        std::cout << "core song as JSON: " << juce::String ((double) text.getNumBytesAsUTF8() / 1.0e6, 2) << " MB\n";
        // Of which: the plugins' specs (instruments and effects, with their
        // settings) and the clips.
        size_t plugins = 0, clipBytes = 0;
        auto size = [] (const juce::var& v) { return (size_t) juce::JSON::toString (v, true).getNumBytesAsUTF8(); };
        const auto core = sync::coreSongJson (sync::coreSongOf (song, sampleRate, {}, instances, skipped));
        for (const auto& track : *core["tracks"].getArray())
        {
            plugins += size (track["instrument"]) + size (track["effects"]);
            clipBytes += size (track["clips"]);
        }
        for (const auto* busses : { "groups", "returns" })
            for (const auto& bus : *core[busses].getArray())
                plugins += size (bus["effects"]);
        plugins += size (core["masterEffects"]);
        std::cout << "  plugins' specs " << juce::String ((double) plugins / 1.0e6, 3) << " MB, clips "
                  << juce::String ((double) clipBytes / 1.0e6, 3) << " MB\n";
    }

    auto generators = song.getGenerators();
    auto denseOf = [] (const model::Generator& g)
    {
        for (const auto& p : g.getPatterns())
            if (p.getName() == "Dense")
                return std::optional<model::Pattern> (p);
        return std::optional<model::Pattern>();
    };
    auto& target = generators[generators.size() / 2];
    auto dense = denseOf (target);
    model::AutomationLane* laneToMove = nullptr;
    auto lanes = target.getAutomationLanes();
    for (auto& lane : lanes)
        if (lane.getTarget() != model::AutomationLane::volumeTarget && lane.getTarget() != model::AutomationLane::panTarget
            && lane.getPoints().size() > 2)
            laneToMove = &lane;
    std::optional<model::Generator> added;

    struct Edit
    {
        const char* name;
        std::function<void (int)> apply;
    };
    const std::vector<Edit> edits {
        { "move one note", [&] (int i)
          {
              auto note = dense->getNotes()[0];
              note.setStart (i % 2 == 0 ? 0.125 : 0.0, nullptr);
          } },
        { "track volume", [&] (int i) { target.setVolumeDb (i % 2 == 0 ? -6.0f : -3.0f, nullptr); } },
        { "move automation point", [&] (int i)
          {
              auto point = laneToMove->getPoints()[1];
              point.setBeat (i % 2 == 0 ? 17.5 : 17.0, nullptr);
          } },
        { "add a track", [&] (int)
          {
              if (added)
              {
                  song.removeGenerator (*added, nullptr);
                  added.reset();
                  return;
              }
              added = song.addGenerator ("Added", "Slate", nullptr);
              auto pattern = added->addPattern ("P", 4.0, nullptr);
              for (int n = 0; n < 16; ++n)
                  pattern.addNote (n * 0.25, 0.2, 60 + n % 12, 100, nullptr);
              song.getPlaylist().addClip (*added, pattern, 0.0, model::ClipPlacement(), nullptr);
          } },
    };

    auto median = [] (std::vector<double> v)
    {
        std::sort (v.begin(), v.end());
        return v.empty() ? 0.0 : v[v.size() / 2];
    };
    std::cout << juce::String ("edit").paddedRight (' ', 24) << "    total   flush convert handover prepare replace garbage\n";
    for (const auto& edit : edits)
    {
        std::vector<double> total, flush, convert, handOver, prepare, replace, garbage;
        // CARVE_BENCH_RUNS: more, to profile.
        const int runs = std::getenv ("CARVE_BENCH_RUNS") != nullptr ? std::atoi (std::getenv ("CARVE_BENCH_RUNS")) : 10;
        for (int i = 0; i < runs * (juce::String (edit.name) == "add a track" ? 2 : 1); ++i)
        {
            edit.apply (i);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            liveSync.flush();
            const auto flushed = juce::Time::getMillisecondCounterHiRes();
            if (! playback->load (song, error))
            {
                std::cerr << edit.name << ": " << error << "\n";
                return 1;
            }
            const auto done = juce::Time::getMillisecondCounterHiRes();
            // The old arrangement is let go by the next block, and freed on
            // the UI thread by the next look at the position.
            audio.clear();
            rig.process (audio);
            const auto collecting = juce::Time::getMillisecondCounterHiRes();
            playback->getPosition();
            const auto collected = juce::Time::getMillisecondCounterHiRes();
            playSome();
            // Adding then removing: time the adds only.
            if (juce::String (edit.name) == "add a track" && ! added)
                continue;
            const auto& t = playback->getLoadTimes();
            total.push_back (done - started);
            flush.push_back (flushed - started);
            convert.push_back (t.convert);
            handOver.push_back (t.handOver);
            prepare.push_back (t.prepare);
            replace.push_back (t.replace);
            garbage.push_back (collected - collecting);
        }
        auto col = [] (double v) { return juce::String (v, 2).paddedLeft (' ', 8); };
        std::cout << juce::String (edit.name).paddedRight (' ', 24) << col (median (total)) << col (median (flush))
                  << col (median (convert)) << col (median (handOver)) << col (median (prepare))
                  << col (median (replace)) << col (median (garbage)) << "\n";
    }
    playback.reset();
    return 0;
}

}
