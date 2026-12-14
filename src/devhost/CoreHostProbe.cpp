// carve-core playing a VST3 / AU instrument that JUCE hosts: the split a
// carve-daw on carve-core would have. JUCE owns the audio device, the plugin
// and its editor window; carve-core owns the song, the timing and the mix,
// and calls the plugin through the instrument host table (carve_engine.h).
//
//   carve-core-host-probe --plugin <path.vst3|.component> [--song <song.json>]
//                         [--track <name>] [--seconds 20] [--buffer 256] [--editor]
//
// With --song, the named track (default: the first) plays the plugin in
// place of its own instrument; the rest stay carve-core's. Halfway through,
// the song is loaded again with another track's volume changed, the way an
// edit reaches the engine: the plugin track's spec is unchanged, so its
// instance must carry on rather than be made again.

#include <atomic>
#include <cstdio>

#include <juce_audio_utils/juce_audio_utils.h>

#include "carve_engine.h"

namespace
{
    std::atomic<int> instancesMade { 0 }, instancesFreed { 0 };

    // What the plugin is told of the transport. carve-core does not pass
    // its position to instruments yet, so this counts the samples rendered
    // at the song's tempo: enough for plugins that will not sound without one.
    struct PlayHead final : juce::AudioPlayHead
    {
        double bpm = 120.0, rate = 48000.0;
        std::int64_t samples = 0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (bpm);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
            info.setTimeInSamples (samples);
            info.setTimeInSeconds ((double) samples / rate);
            info.setPpqPosition ((double) samples / rate * bpm / 60.0);
            info.setIsPlaying (true);
            return info;
        }
    };

    double songBpm = 120.0;

    // One plugin instance as carve-core sees it.
    struct HostedPlugin
    {
        PlayHead playHead;
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::AudioBuffer<float> buffer;
        juce::MidiBuffer midi;
        int maxBlock = 0;
    };

    juce::AudioPluginFormatManager& formats()
    {
        static juce::AudioPluginFormatManager manager;
        static const bool added = [] { juce::addDefaultFormatsToManager (manager); return true; }();
        juce::ignoreUnused (added);
        return manager;
    }

    // The last one made, for the editor window.
    juce::AudioPluginInstance* lastMade = nullptr;

    void* hostCreate (void*, const char* specJson, char* err, size_t errLen)
    {
        auto fail = [err, errLen] (const juce::String& why) -> void*
        {
            juce::String (why).copyToUTF8 (err, errLen);
            return nullptr;
        };

        const auto spec = juce::JSON::parse (juce::String::fromUTF8 (specJson));
        const juce::String path = spec["plugin"];

        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* format : formats().getFormats())
            if (format->fileMightContainThisPluginType (path))
                format->findAllTypesForFile (found, path);

        if (found.isEmpty())
            return fail ("no plugin in " + path);

        // A first guess at the rate: prepare() gives the real one.
        juce::String error;
        auto plugin = formats().createPluginInstance (*found[0], 48000.0, 512, error);
        if (plugin == nullptr)
            return fail (error);

        if (const juce::String state = spec["state"]; state.isNotEmpty())
        {
            juce::MemoryBlock block;
            block.fromBase64Encoding (state);
            plugin->setStateInformation (block.getData(), (int) block.getSize());
        }

        std::printf ("plugin: %s (%s), made on the %s thread\n", found[0]->name.toRawUTF8(), found[0]->pluginFormatName.toRawUTF8(),
                     juce::MessageManager::getInstance()->isThisTheMessageThread() ? "message" : "OTHER");
        ++instancesMade;
        auto* hosted = new HostedPlugin();
        hosted->plugin = std::move (plugin);
        lastMade = hosted->plugin.get();
        return hosted;
    }

    void hostPrepare (void* instance, double sampleRate, uint32_t maxBlock)
    {
        auto& h = *static_cast<HostedPlugin*> (instance);
        h.maxBlock = (int) maxBlock;
        h.playHead.bpm = songBpm;
        h.playHead.rate = sampleRate;
        h.plugin->setPlayHead (&h.playHead);
        h.plugin->setRateAndBufferSizeDetails (sampleRate, h.maxBlock);
        h.plugin->prepareToPlay (sampleRate, h.maxBlock);
        // Room for every channel it has either way, so a block never allocates.
        h.buffer.setSize (std::max ({ 2, h.plugin->getTotalNumInputChannels(), h.plugin->getTotalNumOutputChannels() }), h.maxBlock);
        h.midi.ensureSize (4096);
        std::printf ("prepared at %.0f Hz, %d samples: %d in, %d out channels, accepts MIDI %d\n", sampleRate, h.maxBlock,
                     h.plugin->getTotalNumInputChannels(), h.plugin->getTotalNumOutputChannels(), (int) h.plugin->acceptsMidi());
    }

    void hostRender (void* instance, const CarveHostEvent* events, size_t numEvents, float* left, float* right, uint32_t numSamples)
    {
        auto& h = *static_cast<HostedPlugin*> (instance);
        const int n = std::min ((int) numSamples, h.maxBlock);

        h.midi.clear();
        for (size_t i = 0; i < numEvents; ++i)
            h.midi.addEvent (events[i].data, (int) events[i].size, (int) events[i].offset);

        static std::atomic<int> eventsSeen { 0 };
        if (numEvents > 0 && eventsSeen.fetch_add ((int) numEvents) == 0)
            std::printf ("first events reach the plugin: %d, status %02x note %d at %u\n", (int) numEvents, events[0].data[0], events[0].data[1], events[0].offset);

        juce::AudioBuffer<float> block (h.buffer.getArrayOfWritePointers(), h.buffer.getNumChannels(), n);
        block.clear();
        h.plugin->processBlock (block, h.midi);

        static std::atomic<int> loudBlocks { 0 };
        if (block.getMagnitude (0, n) > 0.0f && loudBlocks.fetch_add (1) == 0)
            std::printf ("the plugin made sound\n");

        h.playHead.samples += n;
        std::copy_n (block.getReadPointer (0), n, left);
        std::copy_n (block.getReadPointer (std::min (1, block.getNumChannels() - 1)), n, right);
    }

    uint32_t hostLatency (void* instance)
    {
        return (uint32_t) juce::jmax (0, static_cast<HostedPlugin*> (instance)->plugin->getLatencySamples());
    }

    void hostDestroy (void* instance)
    {
        auto* h = static_cast<HostedPlugin*> (instance);
        if (lastMade == h->plugin.get())
            lastMade = nullptr;
        h->plugin->releaseResources();
        delete h;
        ++instancesFreed;
    }

    //==============================================================================
    struct Callback final : juce::AudioIODeviceCallback
    {
        CarveEngineAudio* audio = nullptr;
        std::atomic<double> rate { 48000.0 };
        std::atomic<float> peakLoad { 0.0f }, peakLevel { 0.0f };
        std::atomic<int> frames { 0 };
        std::atomic<std::uint64_t> overruns { 0 };

        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                               const juce::AudioIODeviceCallbackContext&) override
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            if (numOut >= 2)
                carve_engine_process (audio, out[0], out[1], (uint32_t) n);
            for (int c = 2; c < numOut; ++c)
                juce::FloatVectorOperations::clear (out[c], n);
            const auto took = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);

            const auto load = (float) (took * rate.load() / std::max (1, n));
            for (auto p = peakLoad.load(); load > p && ! peakLoad.compare_exchange_weak (p, load);) {}
            if (load > 1.0f)
                ++overruns;
            const auto level = numOut > 0 ? juce::FloatVectorOperations::findMaximum (out[0], n) : 0.0f;
            for (auto p = peakLevel.load(); level > p && ! peakLevel.compare_exchange_weak (p, level);) {}
            frames = n;
        }

        void audioDeviceAboutToStart (juce::AudioIODevice* d) override  { rate = d->getCurrentSampleRate(); }
        void audioDeviceStopped() override {}
    };

    struct EditorWindow final : juce::DocumentWindow
    {
        explicit EditorWindow (juce::AudioProcessorEditor* editor)
            : DocumentWindow (editor->getAudioProcessor()->getName() + " (carve-core)", juce::Colours::darkgrey, closeButton)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (editor, true);
            setVisible (true);
        }
        void closeButtonPressed() override  { setVisible (false); }
    };

    juce::String option (const juce::StringArray& args, const juce::String& name, const juce::String& fallback = {})
    {
        const int i = args.indexOf (name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : fallback;
    }

    // The song to play: the given one with one track handed to the plugin, or
    // a few bars of chords on the plugin alone.
    juce::var makeSong (const juce::StringArray& args, const juce::String& pluginPath)
    {
        juce::DynamicObject::Ptr instrument = new juce::DynamicObject();
        instrument->setProperty ("type", "hosted");
        instrument->setProperty ("plugin", pluginPath);

        if (const auto path = option (args, "--song"); path.isNotEmpty())
        {
            auto song = juce::JSON::parse (juce::File (path));
            const auto trackName = option (args, "--track");
            for (auto& track : *song["tracks"].getArray())
                if (trackName.isEmpty() ? &track == &song["tracks"].getArray()->getReference (0) : track["name"].toString() == trackName)
                {
                    track.getDynamicObject()->setProperty ("instrument", juce::var (instrument.get()));
                    track.getDynamicObject()->setProperty ("name", track["name"].toString() + " (plugin)");
                }
            return song;
        }

        juce::Array<juce::var> notes;
        const int chords[4][3] = { { 57, 60, 64 }, { 53, 57, 60 }, { 55, 59, 62 }, { 52, 55, 59 } };
        for (int bar = 0; bar < 4; ++bar)
            for (int p : chords[bar])
            {
                juce::DynamicObject::Ptr n = new juce::DynamicObject();
                n->setProperty ("beat", bar * 4);
                n->setProperty ("length", 3.8);
                n->setProperty ("note", p);
                n->setProperty ("velocity", 90);
                notes.add (juce::var (n.get()));
            }
        juce::DynamicObject::Ptr clip = new juce::DynamicObject();
        clip->setProperty ("start", 0);
        clip->setProperty ("length", 32);
        clip->setProperty ("loop", 16);
        clip->setProperty ("notes", notes);
        juce::DynamicObject::Ptr track = new juce::DynamicObject();
        track->setProperty ("name", "Plugin");
        track->setProperty ("id", "plugin");
        track->setProperty ("volumeDb", -6);
        track->setProperty ("instrument", juce::var (instrument.get()));
        track->setProperty ("clips", juce::Array<juce::var> { juce::var (clip.get()) });
        juce::DynamicObject::Ptr song = new juce::DynamicObject();
        song->setProperty ("bpm", 100);
        song->setProperty ("tail", 2.0);
        song->setProperty ("tracks", juce::Array<juce::var> { juce::var (track.get()) });
        return juce::var (song.get());
    }
}

//==============================================================================
class ProbeApp final : public juce::JUCEApplication, private juce::Timer
{
public:
    const juce::String getApplicationName() override     { return "carve-core-host-probe"; }
    const juce::String getApplicationVersion() override  { return "0"; }

    void initialise (const juce::String& commandLine) override
    {
        const auto args = juce::StringArray::fromTokens (commandLine, true);
        const auto pluginPath = option (args, "--plugin");
        seconds = option (args, "--seconds", "20").getDoubleValue();
        if (pluginPath.isEmpty())
            return fail ("usage: carve-core-host-probe --plugin <path> [--song s.json] [--track name] [--seconds 20] [--buffer 256] [--editor]");

        auto setupError = devices.initialiseWithDefaultDevices (0, 2);
        auto setup = devices.getAudioDeviceSetup();
        setup.bufferSize = option (args, "--buffer", "256").getIntValue();
        if (setupError.isEmpty())
            setupError = devices.setAudioDeviceSetup (setup, true);
        auto* device = devices.getCurrentAudioDevice();
        if (device == nullptr)
            return fail ("no audio device: " + setupError);

        const double rate = device->getCurrentSampleRate();
        callback.rate = rate;
        // Every instance is an external plugin here: no `external`, so
        // their allocations on the audio thread are let be.
        static const CarveInstrumentHost host { nullptr, hostCreate, hostPrepare, hostRender, hostDestroy, hostLatency,
                                                nullptr, nullptr, nullptr };
        engine = carve_engine_new (rate, &host, &callback.audio);
        if (engine == nullptr)
            return fail ("carve-core would not start");
        char err[512] {};

        song = makeSong (args, pluginPath);
        songBpm = song["bpm"];
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        if (carve_engine_load (engine, juce::JSON::toString (song, true).toRawUTF8(), err, sizeof (err)) != 0)
            return fail ("load: " + juce::String (err));
        std::printf ("song loaded in %.0f ms at %.0f Hz, buffer %d\n", juce::Time::getMillisecondCounterHiRes() - t0, rate,
                     device->getCurrentBufferSizeSamples());

        if (args.contains ("--editor") && lastMade != nullptr)
            if (auto* editor = lastMade->createEditorAndMakeActive())
            {
                editorWindow = std::make_unique<EditorWindow> (editor);
                std::printf ("editor open: %d x %d\n", editor->getWidth(), editor->getHeight());
            }

        devices.addAudioCallback (&callback);
        carve_engine_set_playing (engine, 1);
        started = juce::Time::getMillisecondCounterHiRes();
        startTimer (1000);
    }

    void shutdown() override
    {
        stopTimer();
        editorWindow = nullptr;
        devices.removeAudioCallback (&callback);
        devices.closeAudioDevice();
        // The device is stopped: the audio half (and the song in it) can go,
        // then the engine with anything it still had to free.
        carve_engine_audio_free (callback.audio);
        carve_engine_free (engine);
        std::printf ("instances made %d, freed %d\n", instancesMade.load(), instancesFreed.load());
        std::fflush (stdout);
    }

    void systemRequestedQuit() override  { quit(); }
    void anotherInstanceStarted (const juce::String&) override {}

private:
    void fail (const juce::String& why)
    {
        std::printf ("%s\n", why.toRawUTF8());
        std::fflush (stdout);
        setApplicationReturnValue (1);
        quit();
    }

    void timerCallback() override
    {
        const double elapsed = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        const double position = carve_engine_position (engine);
        const float load = callback.peakLoad.exchange (0.0f);
        worst = std::max (worst, load);
        std::printf ("%5.1f s  pos %5.2f s  buffer %d  peak load %5.1f%%  worst %5.1f%%  overruns %llu  out %6.1f dBFS\n", elapsed, position,
                     callback.frames.load(), load * 100.0, worst * 100.0, (unsigned long long) callback.overruns.load(),
                     juce::Decibels::gainToDecibels (callback.peakLevel.exchange (0.0f), -200.0f));

        // An edit while it plays: another track's volume. The plugin track's
        // spec is unchanged, so carve-core must keep its instance.
        if (! edited && elapsed >= seconds / 2.0 && song["tracks"].size() > 1)
        {
            edited = true;
            const int before = instancesMade.load();
            auto other = song["tracks"][1];
            other.getDynamicObject()->setProperty ("volumeDb", (double) other["volumeDb"] - 6.0);
            char err[512] {};
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const int r = carve_engine_load (engine, juce::JSON::toString (song, true).toRawUTF8(), err, sizeof (err));
            std::printf ("edit: %s -6 dB while playing, reloaded in %.1f ms (%s), plugin instances made since: %d\n",
                         other["name"].toString().toRawUTF8(), juce::Time::getMillisecondCounterHiRes() - t0, r == 0 ? "ok" : err,
                         instancesMade.load() - before);
        }

        std::fflush (stdout);
        if (elapsed >= seconds)
        {
            std::printf ("done: worst peak load %.1f%%, overruns %llu\n", worst * 100.0, (unsigned long long) callback.overruns.load());
            quit();
        }
    }

    juce::AudioDeviceManager devices;
    Callback callback;
    CarveEngine* engine = nullptr;
    juce::var song;
    std::unique_ptr<EditorWindow> editorWindow;
    double seconds = 20.0, started = 0.0;
    float worst = 0.0f;
    bool edited = false;
};

START_JUCE_APPLICATION (ProbeApp)
