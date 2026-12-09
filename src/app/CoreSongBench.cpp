// An experiment, not a feature: plays one of carve-core's JSON songs
// (../carve-core/songs) through this app's engine and prints how long the
// engine's audio callback takes, measured the way carve-core's iOS probe
// measures its own (ios/main.m): each callback's time over the time its
// audio lasts, the worst per second. Started by environment variables, so
// nothing a user can reach:
//
//   CARVE_BENCH_CORE_SONG   the song (a path, or a name in the Documents folder)
//   CARVE_BENCH_SECONDS     how long to play (default 20)
//   CARVE_BENCH_BUFFER      the buffer size to ask for (default 256)
//
// The song is rebuilt with this app's own instruments from the same
// settings, so the two engines play the same notes on the same synths.

#include "MainComponent.h"
#include "TransportBar.h"

#include <atomic>
#include <functional>
#include <cstdio>
#include <cstdlib>

#include "kernels/wavetable/WavetableDsp.h"
#include "plugins/FactoryPresets.h"
#include "plugins/DrumSynthPlugin.h"
#include "plugins/WavetablePlugin.h"

namespace carve::app
{

namespace
{
    // The names carve-core's JSON uses, in the order the synth numbers them
    // (carve-core/src/instruments/wavetable/synth.rs and settings.rs).
    const juce::StringArray warpNames { "off", "sync", "bend", "pwm", "mirror", "fm", "feedback", "fold" };
    const juce::StringArray filterNames { "off", "lp12", "lp24", "hp12", "hp24", "bp12", "notch" };
    const juce::StringArray lfoShapeNames { "sine", "triangle", "sawUp", "sawDown", "square", "sampleHold", "smoothRandom" };
    const juce::StringArray modSourceNames { "none", "env2", "env3", "lfo1", "lfo2", "velocity", "note", "modWheel", "random" };
    const juce::StringArray modDestNames { "none", "aPosition", "aWarp", "aPitch", "aLevel", "aDetune", "bPosition",
                                           "bWarp", "bPitch", "bLevel", "bDetune", "subLevel", "noiseLevel", "cutoff",
                                           "resonance", "drive", "lfo1Rate", "lfo2Rate", "pan", "amp" };

    int tableIndex (const juce::var& v)
    {
        if (v.isString())
            for (int i = 0; i < kernels::wt::getNumFactoryTables(); ++i)
                if (kernels::wt::getFactoryTableName (i) == v.toString())
                    return i;

        return (int) v;
    }

    // carve-core's Wavetable JSON as the plugin's tree: the same parameter
    // for parameter, the plugin's defaults for whatever the JSON leaves out
    // (carve-core's defaults are the plugin's).
    juce::ValueTree wavetableState (const juce::var& j)
    {
        juce::ValueTree s ("PLUGIN");
        s.setProperty (te::IDs::type, plugins::WavetablePlugin::xmlTypeName, nullptr);

        auto set = [&s] (const juce::var& from, const char* key, const juce::String& id)
        {
            if (from.hasProperty (key))
                s.setProperty (id, from[key], nullptr);
        };
        auto choice = [&s] (const juce::var& from, const char* key, const juce::String& id, const juce::StringArray& names)
        {
            if (from.hasProperty (key))
                s.setProperty (id, std::max (0, names.indexOf (from[key].toString())), nullptr);
        };

        for (int o = 0; o < 2; ++o)
        {
            const auto osc = j[o == 0 ? "oscA" : "oscB"];
            const juce::String p (o == 0 ? "a" : "b");
            auto id = [&p] (const char* name) { return p + name; };

            set (osc, "on", id ("On"));
            if (osc.hasProperty ("table"))
                s.setProperty (p + "Table", tableIndex (osc["table"]), nullptr);
            set (osc, "position", id ("Pos"));
            set (osc, "semitones", id ("Semi"));
            set (osc, "cents", id ("Fine"));
            set (osc, "level", id ("Level"));
            set (osc, "pan", id ("Pan"));
            set (osc, "voices", id ("Voices"));
            set (osc, "detune", id ("Detune"));
            set (osc, "blend", id ("Blend"));
            set (osc, "width", id ("Width"));
            set (osc, "phase", id ("Phase"));
            set (osc, "randomPhase", id ("Rand"));
            choice (osc, "warp", id ("Warp"), warpNames);
            set (osc, "warpAmount", id ("WarpAmt"));
        }

        for (auto key : { "subOn", "subShape", "subOctave", "subLevel", "noiseOn", "noiseLevel", "noiseColour",
                          "cutoff", "resonance", "drive", "keyTrack", "polyphony", "legato", "glide", "bendRange",
                          "velocity", "volume" })
            set (j, key, key);

        set (j, "envAmount", "filterEnv");
        choice (j, "filter", "filterType", filterNames);

        for (auto [key, prefix] : { std::pair { "amp", "amp" }, { "env2", "env2" }, { "env3", "env3" } })
        {
            const auto env = j[key];
            for (auto [field, suffix] : { std::pair { "attack", "A" }, { "decay", "D" }, { "sustain", "S" }, { "release", "R" } })
                if (env.hasProperty (field))
                    s.setProperty (juce::String (prefix) + suffix, env[field], nullptr);
        }

        for (int i = 0; i < 2; ++i)
        {
            const auto lfo = j[i == 0 ? "lfo1" : "lfo2"];
            const juce::String p = "lfo" + juce::String (i + 1);
            if (lfo.hasProperty ("shape"))
                s.setProperty (p + "Shape", std::max (0, lfoShapeNames.indexOf (lfo["shape"].toString())), nullptr);
            if (lfo.hasProperty ("rateHz"))
                s.setProperty (p + "Rate", lfo["rateHz"], nullptr);
            if (lfo.hasProperty ("retrigger"))
                s.setProperty (p + "Retrig", lfo["retrigger"], nullptr);
        }

        if (const auto* mods = j["mod"].getArray())
            for (int i = 0; i < mods->size(); ++i)
            {
                const auto& m = mods->getReference (i);
                const juce::String p = "m" + juce::String (i + 1);
                s.setProperty (p + "Src", std::max (0, modSourceNames.indexOf (m["source"].toString())), nullptr);
                s.setProperty (p + "Dst", std::max (0, modDestNames.indexOf (m["dest"].toString())), nullptr);
                s.setProperty (p + "Amt", m["amount"], nullptr);
            }

        return s;
    }

    // A factory preset by name, then any knob the JSON sets on top of it.
    juce::ValueTree drumSynthState (te::Edit& edit, const juce::var& j)
    {
        auto plugin = edit.getPluginCache().createNewPlugin (plugins::DrumSynthPlugin::xmlTypeName, {});
        if (plugin == nullptr)
            return {};

        if (j.hasProperty ("preset"))
            plugins::presets::applyFactoryPreset (*plugin, plugins::presets::getFactoryPresetNames (*plugin).indexOf (j["preset"].toString()));

        auto s = plugin->state.createCopy();
        s.removeProperty (te::IDs::id, nullptr);

        if (const auto* props = j.getDynamicObject())
            for (const auto& p : props->getProperties())
                if (p.name.toString() != "type" && p.name.toString() != "preset")
                    s.setProperty (p.name, p.value, nullptr);

        return s;
    }

    // Each track's clips as patterns placed on the playlist: a looped clip is
    // its loop as a pattern, placed end to end and the last one cut to fit.
    void addClips (model::Song& song, model::Generator& generator, const juce::var& clips)
    {
        auto playlist = song.getPlaylist();
        int number = 0;

        for (const auto& clip : *clips.getArray())
        {
            const double start = clip["start"], length = clip["length"];
            const double loop = clip.hasProperty ("loop") ? (double) clip["loop"] : length;
            auto pattern = generator.addPattern ("Clip " + juce::String (++number), loop, nullptr);

            for (const auto& n : *clip["notes"].getArray())
                if ((double) n["beat"] < loop)
                    pattern.addNote (n["beat"], std::min ((double) n["length"], loop - (double) n["beat"]), n["note"],
                                     n.hasProperty ("velocity") ? (int) n["velocity"] : 100, nullptr);

            for (double at = 0.0; at < length - 1.0e-9; at += loop)
            {
                model::ClipPlacement placement;
                placement.length = std::min (loop, length - at);
                playlist.addClip (generator, pattern, start + at, placement, nullptr);
            }
        }
    }

    //==============================================================================
    // Stands between the device and tracktion's callback, timing each call.
    struct TimedCallback final : juce::AudioIODeviceCallback
    {
        explicit TimedCallback (juce::AudioIODeviceCallback& c) : inner (c) {}

        void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                               int numSamples, const juce::AudioIODeviceCallbackContext& context) override
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            inner.audioDeviceIOCallbackWithContext (in, numIn, out, numOut, numSamples, context);
            const auto took = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);

            const auto load = (float) (took * sampleRate.load() / std::max (1, numSamples));
            for (auto p = peak.load(); load > p && ! peak.compare_exchange_weak (p, load);) {}
            if (load > 1.0f)
                ++overruns;

            float level = 0.0f;
            for (int c = 0; c < numOut; ++c)
                if (out[c] != nullptr)
                    level = std::max (level, juce::FloatVectorOperations::findMaximum (out[c], numSamples));
            for (auto l = outputPeak.load(); level > l && ! outputPeak.compare_exchange_weak (l, level);) {}
            ++callbacks;
            frames = numSamples;
        }

        void audioDeviceAboutToStart (juce::AudioIODevice* device) override
        {
            sampleRate = device->getCurrentSampleRate();
            inner.audioDeviceAboutToStart (device);
        }

        void audioDeviceStopped() override                    { inner.audioDeviceStopped(); }
        void audioDeviceError (const juce::String& e) override { inner.audioDeviceError (e); }

        juce::AudioIODeviceCallback& inner;
        std::atomic<double> sampleRate { 48000.0 };
        std::atomic<float> peak { 0.0f }, outputPeak { 0.0f };
        std::atomic<std::uint64_t> callbacks { 0 }, overruns { 0 };
        std::atomic<int> frames { 0 };
    };

    struct Bench final : juce::Timer
    {
        Bench (te::Engine& e, te::Edit& ed, double s, std::function<void()> play) : engine (e), edit (ed), seconds (s)
        {
            auto& dm = engine.getDeviceManager();
            auto& adm = dm.deviceManager;

            // tracktion's DeviceManager is the device callback, privately; a
            // C-style cast reaches the base all the same.
            tracktionCallback = (juce::AudioIODeviceCallback*) &dm;
            timed = std::make_unique<TimedCallback> (*tracktionCallback);
            if (std::getenv ("CARVE_BENCH_NOSWAP") == nullptr)
            {
                adm.removeAudioCallback (tracktionCallback);
                adm.addAudioCallback (timed.get());
            }

            // Not straight away: the device restarts tracktion's callback
            // as it goes back in, and a play before that is lost.
            juce::Timer::callAfterDelay (500, [this, play]
            {
                edit.getTransport().setPosition (te::TimePosition());
                play();
                timed->peak = 0.0f;
                started = juce::Time::getMillisecondCounterHiRes();
                startTimer (250);
            });
        }

        ~Bench() override
        {
            auto& adm = engine.getDeviceManager().deviceManager;
            if (std::getenv ("CARVE_BENCH_NOSWAP") == nullptr)
            {
                adm.removeAudioCallback (timed.get());
                adm.addAudioCallback (tracktionCallback);
            }
        }

        void timerCallback() override
        {
            const double elapsed = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
            if (elapsed < nextReport && elapsed < seconds)
                return;

            nextReport += 1.0;
            auto& adm = engine.getDeviceManager().deviceManager;
            const float p = timed->peak.exchange (0.0f);
            worst = std::max (worst, p);
            std::printf ("%6.2f s  rate %.0f  buffer %d  peak %5.1f%%  worst %5.1f%%  avg %5.1f%%  callbacks %llu  overruns %llu  xruns %d\n",
                         elapsed, timed->sampleRate.load(), timed->frames.load(), p * 100.0, worst * 100.0, adm.getCpuUsage() * 100.0,
                         (unsigned long long) timed->callbacks.load(), (unsigned long long) timed->overruns.load(), adm.getXRunCount());
            std::fflush (stdout);

            if (elapsed >= seconds)
            {
                stopTimer();
                edit.getTransport().stop (false, false);
                std::printf ("done: worst peak load %.1f%%, overruns %llu, xruns %d, output peak %.2f dBFS\n", worst * 100.0,
                             (unsigned long long) timed->overruns.load(), adm.getXRunCount(),
                             juce::Decibels::gainToDecibels (timed->outputPeak.load(), -200.0f));
                std::fflush (stdout);
                juce::JUCEApplicationBase::quit();
            }
        }

        te::Engine& engine;
        te::Edit& edit;
        const double seconds;
        juce::AudioIODeviceCallback* tracktionCallback = nullptr;
        std::unique_ptr<TimedCallback> timed;
        double started = 0.0, nextReport = 0.25;
        float worst = 0.0f;
    };
}

void MainComponent::startCoreSongBench (const juce::File& file, double seconds, int bufferSize)
{
    const auto json = juce::JSON::parse (file);
    if (! json.isObject())
    {
        std::printf ("bench: cannot read %s\n", file.getFullPathName().toRawUTF8());
        std::fflush (stdout);
        return;
    }

    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    auto built = model::Song::create (file.getFileNameWithoutExtension());
    built.setTempo (json["bpm"], nullptr);
    built.setPanLaw (json["panLaw"].toString() == "linear" ? model::Song::PanLaw::linear : model::Song::PanLaw::equalPower, nullptr);
    built.getMasterBus().setVolumeDb ((float) (double) json["masterVolumeDb"], nullptr);

    for (const auto& track : *json["tracks"].getArray())
    {
        const auto instrument = track["instrument"];
        const auto type = instrument["type"].toString();
        const bool wavetable = type == "wavetable";
        if (! wavetable && type != "drumSynth")
        {
            std::printf ("bench: skipping %s (%s)\n", track["name"].toString().toRawUTF8(), type.toRawUTF8());
            continue;
        }

        auto generator = built.addGenerator (track["name"].toString(),
                                            wavetable ? model::Generator::wavetableType : model::Generator::drumSynthType, nullptr);
        generator.setInternalState (wavetable ? wavetableState (instrument) : drumSynthState (*edit, instrument), nullptr);
        generator.setVolumeDb ((float) (double) track["volumeDb"], nullptr);
        generator.setPan ((float) (double) track["pan"], nullptr);
        generator.setMuted ((bool) track["mute"], nullptr);
        addClips (built, generator, track["clips"]);
    }

    // The probe's buffer, so the two are timed against the same deadline.
    auto& adm = engine.getDeviceManager().deviceManager;
    auto setup = adm.getAudioDeviceSetup();
    setup.bufferSize = bufferSize;
    adm.setAudioDeviceSetup (setup, true);

    loadSong (std::move (built));
    std::printf ("bench: %s built and loaded in %.0f ms, device buffer %d\n", file.getFileName().toRawUTF8(),
                 juce::Time::getMillisecondCounterHiRes() - t0,
                 adm.getCurrentAudioDevice() != nullptr ? adm.getCurrentAudioDevice()->getCurrentBufferSizeSamples() : 0);
    std::fflush (stdout);

    // Once the edit has been rebuilt from the song and the generators have
    // made their tables.
    juce::Timer::callAfterDelay (1500, [this, seconds]
    {
        // The master's reference player and analyzer stand outside the song,
        // and carve-core has neither: bypassed, so the two engines do the
        // same work. CARVE_BENCH_KEEP_ANALYZER keeps them, to see their share.
        if (std::getenv ("CARVE_BENCH_KEEP_ANALYZER") == nullptr)
            for (auto& plugin : { analyzerPlugin, referencePlayerPlugin })
                if (plugin != nullptr)
                    plugin->setEnabled (false);

        // As the play button does, in song mode: the whole arrangement.
        transportBar->setPatternMode (false);
        coreSongBench = std::make_unique<Bench> (engine, *edit, seconds, [this] { transportBar->togglePlay(); });
    });
}

} // namespace carve::app
