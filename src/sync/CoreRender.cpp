#include "CoreRender.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>
#include <map>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <set>

#include "base/RealtimeScope.h"
#include "carve_engine.h"
#include "InstrumentTypes.h"
#include "CoreSong.h"
#include "plugins/CorePlugin.h"
#include "plugins/LiveShared.h"
#include "plugins/NoteMonitorKernel.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/UtauSinger.h"
#include "SongPlugins.h"
#include "plugins/VocalModelSinger.h"
#include "RenderPreroll.h"
#include "SongTempo.h"

namespace carve::sync
{

//==============================================================================
namespace
{
    // One line per MIDI message an instrument is handed, with the absolute
    // sample, the same in both engines' logs so they can be diffed.
    void logMidi (const juce::String& who, std::int64_t blockStart, double rate, const std::vector<juce::MidiMessage>& midi)
    {
        for (auto& m : midi)
        {
            auto bytes = juce::String::toHexString (m.getRawData(), juce::jmin (m.getRawDataSize(), 16));
            std::fprintf (stderr, "MIDI %s %lld %s\n", who.toRawUTF8(),
                          (long long) (blockStart + juce::roundToInt (m.getTimeStamp() * rate)), bytes.toRawUTF8());
        }
    }
}

//==============================================================================
namespace
{
    //==============================================================================
    // A song's place for the plugins that play it, by carve-core's names: a
    // generator's instrument "i:<generator id>", an effect "e:<owner>:<effect
    // id>" (its owner as the song names it: a generator's id, "group:<id>",
    // "return:<id>", or empty for the master's chain).
    juce::String instrumentKey (const juce::String& generatorId)  { return "i:" + generatorId; }
    juce::String effectKey (const juce::String& ownerId, const juce::String& effectId)  { return "e:" + ownerId + ":" + effectId; }

    struct Instance;

    // The instances a song is played with now, by their keys: what an
    // instance's latency compensation is worked out from (shiftOf). Playback
    // keeps one for as long as it plays, as a song loaded again takes over
    // what did not change; an export or an analysis has one of its own.
    // Message thread.
    struct LiveInstances
    {
        std::map<juce::String, Instance*> byKey;
    };

    //==============================================================================
    // carve-core's instrument host (carve_engine.h): each generator's
    // instrument and each effect the song names, driven as tracktion's
    // PluginNode drove it, so songs sound as they did. Carve's own plugins
    // are their kernels (plugins::CorePlugin), read from their PLUGIN trees;
    // an external plugin is the HostedInstance hosting it.
    struct Host
    {
        std::optional<model::Song> song;   // the song loaded next: its automation, its routing
        std::shared_ptr<const TempoSequence> tempo;   // the song's, for a kernel that reads it
        double sampleRate = 48000.0;
        std::int64_t preroll = 0;   // samples of silence each instrument runs before the song
        // Playback (CorePlayback) rather than an export: the plugins are the
        // ones the user is playing and editing, so they are not reset,
        // primed, switched to non-realtime or deinitialised, and they are
        // told whether the transport runs rather than that they render.
        bool playback = false;
        std::atomic<bool> playing { false };
        std::shared_ptr<LiveInstances> live;   // the next song's (playbackLive, or one of its own)
        std::shared_ptr<LiveInstances> playbackLive = std::make_shared<LiveInstances>();

        // Playback's kernels, by the tree they read: a track a song loaded
        // again makes anew plays on with the same kernel. Message thread.
        struct Kept
        {
            juce::String key;          // the plugin's model id
            juce::ValueTree state;     // its tree; for a made-up one, the type's
            bool madeUp = false;
            std::weak_ptr<plugins::CorePlugin> plugin;
            double sampleRate = 0.0;
            int maxBlock = 0;
        };
        std::vector<Kept> kept;
    };

    struct Instance
    {
        // One of the two: Carve's own plugin, or an external one.
        std::shared_ptr<plugins::CorePlugin> core;
        std::shared_ptr<plugins::HostedInstance> hosted;
        bool enabled = true;         // an external plugin switched on (its tree's "enabled")

        juce::String key;            // in `live`
        std::shared_ptr<LiveInstances> live;
        std::optional<model::Song> song;
        std::shared_ptr<const TempoSequence> tempo;
        std::optional<TempoSequence::Position> tempoPosition;

        double sampleRate = 48000.0;
        int maxBlock = 0;
        std::vector<juce::MidiMessage> midi;
        std::int64_t position = 0;   // samples rendered: the edit time of the next block
        bool effect = false;         // processes the block in place, rather than writing it
        bool primed = false;         // run through what an export runs before the song (prime)
        std::vector<float> primeLeft, primeRight;   // prime's silence, made in prepare
        bool hearsSidechain = false;          // the song gives it a sidechain source
        std::vector<plugins::SidechainWire> wires;   // a core plugin's, from its tree
        juce::AudioBuffer<float> sidechain;   // the channels a sidechained effect processes
        std::vector<juce::MidiMessage> subMidi;   // a sub-block's share of `midi`
        int subBlock = 0;                     // samples per automation read; 0 the whole block
        std::optional<std::int64_t> shift;    // samples the plugin's edit time trails the song by
        juce::String logAs;          // CARVE_LOG_MIDI: the generator id its MIDI is logged under

        // A drum kit's instrument, in playback: what counts the notes it is
        // handed for the kit's pads to light (NoteMonitorKernel), in the
        // Shared kept for the generator (LiveShared::monitorKey).
        std::shared_ptr<plugins::NoteMonitorKernel::Shared> monitorShared;
        std::optional<plugins::NoteMonitorKernel> monitor;
        const Host* host = nullptr;  // the host it was made by, for whether the song plays
        // Made for playback, not an export or an analysis. Its own, not the
        // host's: the host is shared, and an analysis set up while the song
        // plays (Mix Check) turns the host's off under instances playing.
        bool playback = false;
        bool initialised = false;    // counted as a user of the external plugin, undone by destroy

        // A plugin's parameters: one curve per automated one (null for the
        // rest), and room for a block's values and MIDI. An external
        // plugin's are its HostedInstance's, 0 to 1.
        std::vector<std::unique_ptr<plugins::AutomationStream>> automation;
        std::vector<std::optional<float>> fixed;   // a curve too short to follow: its one value
        std::vector<float> values;
        std::vector<const juce::MidiMessage*> midiPointers;
        double latencySeconds = 0.0;   // the kernel's latency: samples at the rate prepared for

        bool isAutomated() const
        {
            // As tracktion's Plugin::isAutomationNeeded had it: a curve of
            // even one point has an external plugin's parameters read as it goes.
            if (hosted != nullptr)
                return std::any_of (automation.begin(), automation.end(), [] (const auto& a) { return a != nullptr; })
                    || std::any_of (fixed.begin(), fixed.end(), [] (const auto& f) { return f.has_value(); });
            return std::any_of (automation.begin(), automation.end(), [] (const auto& a) { return a != nullptr; });
        }

        // In samples, as tracktion's PluginNode rounds it. `ifEnabled`: none
        // for a bypassed external plugin, as the graph counts it.
        std::int64_t latencySamples (bool ifEnabled = true) const
        {
            if (hosted != nullptr)
                return ! ifEnabled || enabled ? juce::jmax (0, juce::roundToInt (hosted->getLatencySeconds() * sampleRate)) : 0;
            if (core != nullptr)
                return juce::jmax (0, juce::roundToInt (latencySeconds * sampleRate));
            return 0;
        }
    };

    //==============================================================================
    // The model's automation of one of a generator's plugins (`target`: the
    // effect's id, or the instrument's): each automated parameter's points,
    // in seconds. Effects of busses and the master have none.
    void readAutomation (Instance& i, const model::Song& song, const juce::String& generatorId, const juce::String& target)
    {
        auto& plugin = *i.core;
        i.automation.resize (plugin.getNumParameters());
        i.fixed.resize (plugin.getNumParameters());
        auto generator = song.findGenerator (generatorId);
        if (! generator)
            return;

        for (size_t p = 0; p < plugin.getNumParameters(); ++p)
        {
            const auto& info = plugin.getParameterInfo (p);
            std::vector<plugins::AutomationStream::Point> points;
            for (const auto& lane : generator->getAutomationLanes())
                if (lane.getTarget() == target && lane.getParam() == info.id)
                    for (const auto& point : lane.getPoints())
                        points.push_back ({ song.secondsFromBeats (point.getBeat()), point.getValue(), point.getCurve() });
            if (points.empty())
                continue;
            auto stream = std::make_unique<plugins::AutomationStream> (std::move (points), juce::Range<float> (info.start, info.end));
            if (stream->isEmpty())
                i.fixed[p] = stream->fixedValue();
            else
                i.automation[p] = std::move (stream);
        }
    }

    // The same for an external plugin's parameters, by the ids its
    // HostedInstance gives them (those of tracktion's ExternalPlugin, which
    // the lanes were saved with), 0 to 1.
    void readHostedAutomation (Instance& i, const model::Song& song, const juce::String& generatorId, const juce::String& target)
    {
        const auto& parameters = i.hosted->getParameters();
        i.automation.resize (parameters.size());
        i.fixed.resize (parameters.size());
        auto generator = song.findGenerator (generatorId);
        if (! generator)
            return;

        for (size_t p = 0; p < parameters.size(); ++p)
        {
            std::vector<plugins::AutomationStream::Point> points;
            for (const auto& lane : generator->getAutomationLanes())
                if (lane.getTarget() == target && lane.getParam() == parameters[p].id)
                    for (const auto& point : lane.getPoints())
                        points.push_back ({ song.secondsFromBeats (point.getBeat()), point.getValue(), point.getCurve() });
            if (points.empty())
                continue;
            auto stream = std::make_unique<plugins::AutomationStream> (std::move (points), juce::Range<float> (0.0f, 1.0f));
            if (stream->isEmpty())
                i.fixed[p] = stream->fixedValue();
            else
                i.automation[p] = std::move (stream);
        }
    }

    // A core plugin for a plugin of the song. Playback's plays on through a
    // song loaded again (Host::kept) -- the same tree, or for a tree made up
    // the same model id and type -- from the Shared kept for its model id
    // (the one the app's windows read); an export's and an analysis's is a
    // new one of its own (CorePlugin.h).
    std::shared_ptr<plugins::CorePlugin> corePluginFor (Host& host, const CorePluginRef& ref)
    {
        const auto& state = ref.state;
        if (! plugins::isCorePluginType (state[model::ids::type].toString()))
            return nullptr;

        if (! host.playback)
            return plugins::makeCorePlugin (state, ref.key, true);

        std::erase_if (host.kept, [] (const Host::Kept& k) { return k.plugin.expired(); });
        for (const auto& k : host.kept)
            if (k.key == ref.key
                && (k.state == state || (ref.madeUp && k.madeUp && k.state[model::ids::type] == state[model::ids::type])))
                return k.plugin.lock();

        std::shared_ptr<plugins::CorePlugin> made = plugins::makeCorePlugin (state, ref.key, false);
        if (made != nullptr)
            host.kept.push_back ({ ref.key, state, ref.madeUp, made });
        return made;
    }

    // A host of a caller's own for the instruments made on this thread now
    // (CorePreview, on its worker): the process has one host table, and the
    // message thread may point theHost() at another song meanwhile.
    thread_local Host* ownHost = nullptr;

    void* create (void* context, const char* specJson, char*, size_t)
    {
        auto& host = ownHost != nullptr ? *ownHost : *static_cast<Host*> (context);
        const auto spec = juce::JSON::parse (juce::String::fromUTF8 (specJson));
        const juce::String generatorId = spec["generator"];
        const juce::String busId = spec["bus"];
        const juce::String effectId = spec["effect"];

        // { "effect": id, "generator" or "bus": its owner, or neither for the
        // master's } or { "generator": id } for an instrument. One the Edit
        // has no plugin for -- an external plugin this machine cannot load,
        // say -- is still made, as tracktion's graph has it: an effect that
        // passes its input through, an instrument that is silent.
        ModelInstances instances (*host.song);
        auto* instance = new Instance();
        instance->effect = effectId.isNotEmpty();
        const auto owner = busId.isNotEmpty() ? busId : generatorId;
        const auto found = instance->effect ? instances.effect (owner, effectId) : instances.instrument (generatorId);
        if (found.hosted != nullptr)
        {
            instance->hosted = found.hosted;
            if (host.song && busId.isEmpty() && generatorId.isNotEmpty())
                readHostedAutomation (*instance, *host.song, generatorId,
                                      instance->effect ? effectId : juce::String (model::AutomationLane::instrumentTarget));
        }
        else if (found.exists())
        {
            instance->core = corePluginFor (host, found);
        }
        if (instance->core != nullptr)
        {
            if (host.song && busId.isEmpty() && generatorId.isNotEmpty())
            {
                readAutomation (*instance, *host.song, generatorId, instance->effect ? effectId : juce::String (model::AutomationLane::instrumentTarget));

                // A sampler's sounds and an SF2 player's font are the
                // generator's, not its tree's.
                if (! host.playback && ! instance->effect)
                    if (auto generator = host.song->findGenerator (generatorId))
                    {
                        plugins::setSamplerSounds (*instance->core, samplerSoundsOf (*generator));
                        plugins::setSoundFontSource (*instance->core, generator->getSoundFontFile(),
                                                     generator->getSoundFontBank(), generator->getSoundFontProgram());
                    }
            }
            else
            {
                instance->automation.resize (instance->core->getNumParameters());
                instance->fixed.resize (instance->core->getNumParameters());
            }
            instance->values.resize (instance->core->getNumParameters());
        }
        instance->hearsSidechain = spec["sidechain"].toString().isNotEmpty();

        // The sidechain's wires: a song's own (from before Carve set them
        // itself), or the ones tracktion guessed for a plugin given a source
        // and no wires (guessSidechainWires). And a compressor's trigger, which hears them.
        if (instance->hearsSidechain && (instance->core != nullptr || instance->hosted != nullptr))
        {
            instance->wires = plugins::sidechainWiresOf (found.state);
            if (instance->wires.empty())
                instance->wires = plugins::guessSidechainWires (instance->core != nullptr ? instance->core->getNumInputChannels()
                                                                                          : instance->hosted->getNumInputs());
        }
        if (instance->core != nullptr)
            plugins::setSidechainTrigger (*instance->core, instance->hearsSidechain);
        instance->key = instance->effect ? effectKey (owner, effectId) : instrumentKey (generatorId);
        instance->live = host.live;
        instance->live->byKey[instance->key] = instance;
        instance->song = host.song;
        instance->tempo = host.tempo;
        if (! instance->effect && std::getenv ("CARVE_LOG_MIDI") != nullptr)
            instance->logAs = generatorId;
        if (host.playback && ! instance->effect && host.song)
            if (const auto generator = host.song->findGenerator (generatorId); generator && generator->hasPads())
            {
                instance->monitorShared = plugins::LiveShared::obtain<plugins::NoteMonitorKernel> (plugins::LiveShared::monitorKey (generatorId));
                instance->monitor.emplace (*instance->monitorShared);
                instance->midiPointers.reserve (1024);
            }
        instance->position = host.playback ? 0 : -host.preroll;
        instance->primed = host.playback;   // playback starts where it is, with nothing to throw away
        instance->host = &host;
        instance->playback = host.playback;
        return instance;
    }

    void process (Instance&, juce::AudioBuffer<float>&);

    void render (void* instance, const CarveHostEvent* events, size_t numEvents, float* left, float* right, uint32_t numSamples);

    bool hasPlugin (const Instance& i)  { return i.hosted != nullptr || i.core != nullptr; }

    // The audio half of prepare, run at the first block, on whichever thread
    // renders.
    void prime (Instance& i)
    {
        i.primed = true;
        // What tracktion's renderer does to a plugin from outside before an
        // export (Renderer::RenderTask's setAllPluginsRealtime and
        // flushAllPlugins), after prepare has told it it is not running in
        // real time: reset, and fed silence until it gives silence back
        // (HostedInstance::startOver, which a render of tracktion's has done
        // already if this one follows it at once).
        if (i.hosted != nullptr)
        {
            if (i.enabled)
                i.hosted->startOver();
            else
                i.hosted->takeStartOverPending();
        }

        // An export starts early and throws the start away, so an instrument
        // has run that much silence before the song: a resampler's phase, say,
        // depends on it. Run the same here.
        while (i.position < 0)
        {
            std::fill (i.primeLeft.begin(), i.primeLeft.end(), 0.0f);
            std::fill (i.primeRight.begin(), i.primeRight.end(), 0.0f);
            render (&i, nullptr, 0, i.primeLeft.data(), i.primeRight.data(), (uint32_t) std::min<std::int64_t> (i.maxBlock, -i.position));
        }
    }

    void render (void* instance, const CarveHostEvent* events, size_t numEvents, float* left, float* right, uint32_t numSamples)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (! hasPlugin (i))
        {
            // No plugin (create): silence, or the input as it is.
            if (! i.effect)
                for (auto* channel : { left, right })
                    juce::FloatVectorOperations::clear (channel, (int) numSamples);
            return;
        }
        if (! i.primed)
            prime (i);
        const int n = (int) numSamples;

        i.midi.clear();
        for (size_t e = 0; e < numEvents; ++e)
            i.midi.emplace_back (events[e].data, (int) events[e].size, (double) events[e].offset / i.sampleRate);
        if (i.logAs.isNotEmpty())
            logMidi (i.logAs, i.position, i.sampleRate, i.midi);
        if (i.monitor)
        {
            i.midiPointers.clear();
            for (const auto& message : i.midi)
                if (i.midiPointers.size() < i.midiPointers.capacity())
                    i.midiPointers.push_back (&message);
            kernels::ProcessBlock block;
            block.numSamples = n;
            block.midi = { i.midiPointers.data(), i.midiPointers.size() };
            i.monitor->process (block);
        }

        float* channels[] = { left, right };
        juce::AudioBuffer<float> buffer (channels, 2, n);
        if (! i.effect)
            buffer.clear();
        process (i, buffer);
    }

    // Where the next block is in the song. An export only ever plays on, so
    // this is where the count already is -- after prime, which runs the
    // silence before the song first, as render would have.
    void locate (void* instance, std::int64_t sample)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (hasPlugin (i) && ! i.primed)
            prime (i);
        i.position = sample;
    }

    //==============================================================================
    // How late a plugin's input is, in samples: the latency of what comes
    // before it, as tracktion's graph lines its tracks up. PluginNode reads
    // a plugin's automation (and tells it the edit time) that much earlier
    // (automationAdjustmentTime), so both move with the sound it acts on.
    //
    // Worked out from the song, as tracktion works it out from the Edit's
    // plugin lists: a generator's track holds its instrument, its effects,
    // its fader and then its sends (post-fader); a group's track the tracks
    // routed into it; a return's the sends to it. What plays nothing here --
    // a muted track's effects, which tracktion still counts, carve-core
    // makes too (and never runs) so they count here.
    class Latencies
    {
    public:
        Latencies (const model::Song& s, const LiveInstances& l) : song (s), live (l) {}

        std::int64_t before (const juce::String& key) const
        {
            if (key.startsWith ("i:"))
                return latencyOf (key);   // nothing reaches a generator's track before its instrument

            const auto rest = key.fromFirstOccurrenceOf ("e:", false, false);
            const auto effectId = rest.fromLastOccurrenceOf (":", false, false);
            const auto owner = rest.upToLastOccurrenceOf (":", false, false);

            if (owner.isEmpty())
            {
                std::int64_t slowest = 0;
                for (const auto& generator : song.getSoundingGenerators())
                    if (groupOf (generator).isEmpty())
                        slowest = std::max (slowest, outputOfGenerator (generator));
                for (const auto& group : song.getGroups())
                    slowest = std::max (slowest, outputOfBus ("group:" + group.getId()));
                for (const auto& ret : song.getReturns())
                    slowest = std::max (slowest, outputOfBus ("return:" + ret.getId()));
                return slowest + upTo (masterChain(), {}, effectId);
            }

            if (owner.startsWith ("group:") || owner.startsWith ("return:"))
                return inputOfBus (owner) + upTo (busChain (owner), owner, effectId);

            return upTo (chainOf (owner), owner, effectId, instrumentKey (owner));
        }

    private:
        std::int64_t latencyOf (const juce::String& key) const
        {
            const auto found = live.byKey.find (key);
            return found != live.byKey.end() ? found->second->latencySamples() : 0;
        }

        // The chain's plugins up to and including `effectId` (all of them
        // when empty), after `first` (an instrument).
        std::int64_t upTo (const std::vector<model::Effect>& chain, const juce::String& owner, const juce::String& effectId,
                           const juce::String& first = {}) const
        {
            std::int64_t total = first.isNotEmpty() ? latencyOf (first) : 0;
            for (const auto& effect : chain)
            {
                total += latencyOf (effectKey (owner, effect.getId()));
                if (effect.getId() == effectId)
                    break;
            }
            return total;
        }

        std::vector<model::Effect> chainOf (const juce::String& generatorId) const
        {
            auto generator = song.findGenerator (generatorId);
            return generator ? generator->getEffectChain().getEffects() : std::vector<model::Effect>();
        }

        std::vector<model::Effect> busChain (const juce::String& busId) const
        {
            const auto id = busId.fromFirstOccurrenceOf (":", false, false);
            if (busId.startsWith ("group:"))
                if (auto group = song.findGroup (id))
                    return group->getEffectChain().getEffects();
            for (const auto& ret : song.getReturns())
                if (busId == "return:" + ret.getId())
                    return ret.getEffectChain().getEffects();
            return {};
        }

        std::vector<model::Effect> masterChain() const
        {
            auto chain = song.getMasterBus().getEffectChain().getEffects();
            for (const auto& effect : song.getMasteringChain().getEffectChain().getEffects())
                chain.push_back (effect);
            return chain;
        }

        // A group id naming no group is no group.
        juce::String groupOf (const model::Generator& generator) const
        {
            const auto group = generator.getGroupId();
            return group.isNotEmpty() && song.findGroup (group) ? group : juce::String();
        }

        std::int64_t outputOfGenerator (const model::Generator& generator) const
        {
            return upTo (generator.getEffectChain().getEffects(), generator.getId(), {}, instrumentKey (generator.getId()));
        }

        std::int64_t inputOfBus (const juce::String& busId) const
        {
            std::int64_t slowest = 0;
            for (const auto& generator : song.getSoundingGenerators())
            {
                if (busId == "group:" + groupOf (generator))
                    slowest = std::max (slowest, outputOfGenerator (generator));
                for (const auto& send : generator.getSends())
                    if (busId == "return:" + send.getReturnId())
                        slowest = std::max (slowest, outputOfGenerator (generator));
            }
            return slowest;
        }

        std::int64_t outputOfBus (const juce::String& busId) const
        {
            return inputOfBus (busId) + upTo (busChain (busId), busId, {});
        }

        const model::Song& song;
        const LiveInstances& live;
    };

    std::int64_t shiftOf (const Instance& i)
    {
        if (! i.song)
            return 0;
        return Latencies (*i.song, *i.live).before (i.key);
    }

    //==============================================================================
    // A core plugin's (sub-)block, as tracktion ran the same kernel, so songs
    // sound as they did.
    void processCore (Instance& i, juce::AudioBuffer<float>& part, const std::vector<juce::MidiMessage>& midi, double time,
                      bool playing, bool rendering) noexcept
    {
        auto& plugin = *i.core;
        const auto& info = plugin.getInfo();

        // The tree's values, and the curves' where a parameter is automated
        // (updateParameterStreams, at the block's start).
        plugin.getValues (i.values);
        for (size_t p = 0; p < i.automation.size(); ++p)
            if (i.automation[p] != nullptr)
                i.values[p] = i.automation[p]->valueAt (time);
            else if (i.fixed[p])
                i.values[p] = *i.fixed[p];

        constexpr int maxChannels = 8;
        std::array<float*, maxChannels> channels {};
        const auto numChannels = juce::jmin (maxChannels, part.getNumChannels());
        for (int channel = 0; channel < numChannels; ++channel)
            channels[(size_t) channel] = part.getWritePointer (channel);

        kernels::ProcessBlock block;
        block.channels = channels.data();
        block.numChannels = numChannels;
        block.numSamples = part.getNumSamples();
        block.parameters = i.values;
        block.time = time;
        block.playing = playing;
        block.rendering = rendering;

        if (info.readsTempo && i.tempoPosition)
        {
            i.tempoPosition->set (time);
            block.bpm = juce::jmax (1.0, i.tempoPosition->getTempo());
        }

        if (info.takesMidi)
        {
            i.midiPointers.clear();
            for (const auto& message : midi)
                if (i.midiPointers.size() < i.midiPointers.capacity())
                    i.midiPointers.push_back (&message);
            block.midi = { i.midiPointers.data(), i.midiPointers.size() };
        }

        plugin.process (block);
    }

    // An external plugin's (sub-)block, as tracktion's PluginNode ran one:
    // its automated parameters read at the block's start
    // (applyToBufferWithAutomation), then the plugin.
    void processHosted (Instance& i, juce::AudioBuffer<float>& part, const std::vector<juce::MidiMessage>& midi, double time,
                        bool playing) noexcept
    {
        if (! i.enabled || ! i.hosted->isLoaded())
            return;

        const auto& parameters = i.hosted->getParameters();
        for (size_t p = 0; p < i.automation.size() && p < parameters.size(); ++p)
            if (i.automation[p] != nullptr)
                plugins::HostedInstance::setValue (parameters[p], i.automation[p]->valueAt (time));
            else if (i.fixed[p])
                plugins::HostedInstance::setValue (parameters[p], *i.fixed[p]);

        i.midiPointers.clear();
        for (const auto& message : midi)
            if (i.midiPointers.size() < i.midiPointers.capacity())
                i.midiPointers.push_back (&message);

        plugins::HostedInstance::Block block;
        block.audio = &part;
        block.numSamples = part.getNumSamples();
        block.midi = i.midiPointers.data();
        block.numMidi = i.midiPointers.size();
        block.playing = playing;
        block.timeSeconds = time;
        i.hosted->process (block);
    }

    void process (Instance& i, juce::AudioBuffer<float>& buffer)
    {
        const int n = buffer.getNumSamples();
        const auto blockStart = (double) i.position / i.sampleRate;
        const auto blockLength = (double) (i.position + n) / i.sampleRate - blockStart;
        const auto adjust = (double) -i.shift.value_or (0) / i.sampleRate;

        // PluginNode::process: an automated plugin goes in sub-blocks, each
        // reading its parameters at its own start, with the MIDI split to
        // match.
        const int subBlock = i.subBlock > 0 ? i.subBlock : n;
        int midiIndex = 0;
        for (int done = 0; done < n;)
        {
            const int len = std::min (subBlock, n - done);
            const auto propStart = done / (double) n;
            const auto propEnd = (done + len) / (double) n;
            const auto subStart = blockLength * propStart;
            const auto subEnd = blockLength * propEnd;

            auto* midi = &i.midi;
            if (len < n)
            {
                i.subMidi.clear();
                for (; midiIndex < (int) i.midi.size(); ++midiIndex)
                {
                    const auto& m = i.midi[(size_t) midiIndex];
                    if (m.getTimeStamp() >= subEnd)
                        break;
                    i.subMidi.emplace_back (m, m.getTimeStamp() - subStart);
                }
                midi = &i.subMidi;
            }

            juce::AudioBuffer<float> part (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), done, len);
            const auto time = blockStart + subStart + adjust;
            const bool playback = i.playback;
            const bool playing = playback ? i.host->playing.load (std::memory_order_relaxed) : true;
            if (i.core != nullptr)
                processCore (i, part, *midi, time, playing, ! playback);
            else
                processHosted (i, part, *midi, time, playing);
            done += len;
        }
        i.position += n;
    }

    // The channels a sidechained plugin gets, as tracktion's graph lays them
    // out (EditNodeBuilder createSidechainInputNodeForPlugin, PluginNode):
    // each wire adds a source channel -- the track's own first, then the
    // sidechain source's -- into a plugin channel. None at all: the track
    // as it is.
    int sidechainChannels (const Instance& i)
    {
        int inputs = 2;
        for (const auto& wire : i.wires)
            inputs = juce::jmax (inputs, wire.dest + 1);
        if (i.core != nullptr)   // as many out as in, up to the kernel's most
            return juce::jmax (inputs, juce::jmin (inputs, i.core->getInfo().maxOutputChannels));
        return juce::jmax (inputs, juce::jmax (1, i.hosted->getNumOutputs()));   // the hosted plugin's
    }

    void renderSidechain (void* instance, float* left, float* right, const float* sideLeft, const float* sideRight, uint32_t numSamples)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (! hasPlugin (i))
            return;
        if (! i.primed)
            prime (i);
        const int n = (int) numSamples;
        i.midi.clear();

        const int numWires = (int) i.wires.size();
        const int channelCount = i.sidechain.getNumChannels();
        if (numWires == 0 || channelCount <= 0)
        {
            float* channels[] = { left, right };
            juce::AudioBuffer<float> buffer (channels, 2, n);
            return process (i, buffer);
        }

        juce::AudioBuffer<float> buffer (i.sidechain.getArrayOfWritePointers(), channelCount, n);
        buffer.clear();
        const float* sources[] = { left, right, sideLeft, sideRight };
        auto wire = [&] (int from, int to)
        {
            if (juce::isPositiveAndBelow (from, 4) && juce::isPositiveAndBelow (to, buffer.getNumChannels()))
                buffer.addFrom (to, 0, sources[from], n);
        };
        for (const auto& w : i.wires)
            wire (w.source, w.dest);

        process (i, buffer);
        juce::FloatVectorOperations::copy (left, buffer.getReadPointer (0), n);
        juce::FloatVectorOperations::copy (right, buffer.getReadPointer (1), n);
    }

    // The rest of prepare: what both kinds of plugin do the same.
    void prepareCommon (Instance& i, double sampleRate, uint32_t maxBlock)
    {
        // shouldUseFineGrainAutomation: automation (curves or modifiers)
        // makes tracktion read a plugin's parameters every 128 samples.
        if (i.isAutomated())
        {
            i.subBlock = std::max (128, 128 * juce::roundToInt (sampleRate / 44100.0));
            i.subMidi.reserve (1024);
        }

        // Prepared after what comes before it in the song (carve-core makes
        // the tracks first, then the busses, then the master's chain), so
        // all it waits for is here.
        i.shift = shiftOf (i);

        // The rest is audio, and waits for the first block (prime): this
        // runs on the message thread, which a mix analysis must not hold up
        // for what can take a few hundred milliseconds of rendering. Its
        // buffers are made here, as the render must not allocate.
        if (! i.playback)
        {
            i.primeLeft.assign ((size_t) maxBlock, 0.0f);
            i.primeRight.assign ((size_t) maxBlock, 0.0f);
        }
    }

    void prepareCore (Instance& i, double sampleRate, uint32_t maxBlock)
    {
        auto& plugin = *i.core;
        // Playback's kernel is shared by the instances made over it (a
        // track made again while playing carries on): prepared once at this
        // rate and block size, as tracktion initialises a plugin once.
        auto* kept = [&]() -> Host::Kept*
        {
            if (! i.playback)
                return nullptr;
            for (auto& k : const_cast<Host*> (i.host)->kept)
                if (k.plugin.lock() == i.core)
                    return &k;
            return nullptr;
        }();
        if (kept == nullptr || ! plugin.isPrepared() || ! juce::exactlyEqual (kept->sampleRate, sampleRate) || kept->maxBlock != (int) maxBlock)
        {
            plugin.prepare (sampleRate, (int) maxBlock);
            if (kept != nullptr)
            {
                kept->sampleRate = sampleRate;
                kept->maxBlock = (int) maxBlock;
            }
        }
        i.latencySeconds = plugin.getLatencySamples() / sampleRate;
        if (plugin.getInfo().takesMidi)
            i.midiPointers.reserve (1024);
        if (i.tempo != nullptr)
            i.tempoPosition.emplace (*i.tempo);
    }

    void prepareHosted (Instance& i, double sampleRate, uint32_t maxBlock)
    {
        auto& hosted = *i.hosted;
        const plugins::HostedInstance::Format format { sampleRate, (int) maxBlock, false };
        i.midiPointers.reserve (1024);

        // The song's tempo, for a plugin that follows it.
        if (auto tempo = i.tempo)
            hosted.setTimeDescriber ([tempo] (double seconds, juce::AudioPlayHead::PositionInfo& info)
            {
                auto position = TempoSequence::Position (*tempo);
                position.set (seconds);
                const auto signature = position.getTimeSignature();
                info.setBpm (position.getTempo());
                info.setTimeSignature (juce::AudioPlayHead::TimeSignature { signature.numerator, signature.denominator });
                info.setPpqPositionOfLastBarStart (position.getPpqTimeOfBarStart());
                info.setPpqPosition (std::max (position.getPpqTimeOfBarStart(), position.getPpqTime()));
            }, &i);

        if (i.playback)
        {
            // Playback's instances share the plugin's one preparation, which
            // they never undo: a track re-made while playing carries on.
            if (! hosted.isInUse() && hosted.addUser (format))
                hosted.reset();
            hosted.playbackFormat = format;
            return;
        }
        // Counted, so destroy leaves a plugin playback holds prepared; at
        // this rate and block size even then (prepared again when they
        // change, and reset, as tracktion's plugins did). Held by playback (the main
        // Edit's, exported while carve-core plays it), it is started over as
        // a new instance besides: preparing again would leave it as it was,
        // and reset alone does not start every plugin over
        // (--check-reinitialise, "reset while held"). Started over itself in
        // prime.
        const bool held = hosted.isInUse();
        if (hosted.addUser (format))
            hosted.reset();
        i.initialised = true;
        if (held)
            hosted.initialiseAgain (format);
        if (i.enabled)
            hosted.setNonRealtime (true);
    }

    void prepare (void* instance, double sampleRate, uint32_t maxBlock)
    {
        auto& i = *static_cast<Instance*> (instance);
        i.sampleRate = sampleRate;
        i.maxBlock = (int) maxBlock;
        if (! hasPlugin (i))
            return;
        i.midi.reserve (1024);
        if (i.effect && i.hearsSidechain)
            i.sidechain.setSize (sidechainChannels (i), (int) maxBlock);
        if (i.core != nullptr)
            prepareCore (i, sampleRate, maxBlock);
        else
            prepareHosted (i, sampleRate, maxBlock);
        prepareCommon (i, sampleRate, maxBlock);
    }

    uint32_t latency (void* instance)
    {
        return (uint32_t) static_cast<Instance*> (instance)->latencySamples (false);
    }

    void destroy (void* instance)
    {
        auto* i = static_cast<Instance*> (instance);
        if (const auto found = i->live->byKey.find (i->key); found != i->live->byKey.end() && found->second == i)
            i->live->byKey.erase (found);

        // Playback leaves the plugin as it found it: the app still has it,
        // and a newer instance (the song loaded again) may be playing it.
        // A core plugin is the instance's own, or playback's (Host::kept).
        if (i->hosted != nullptr)
            i->hosted->clearTimeDescriber (i);
        if (i->playback || i->hosted == nullptr)
        {
            delete i;
            return;
        }
        auto& hosted = *i->hosted;
        hosted.setNonRealtime (false);
        if (i->initialised)
            hosted.removeUser();
        // Still held by playback (the main Edit's, exported meanwhile): back
        // to playback's rate and block size, and started over as a new
        // instance, so what the export left in it (voices, a reverb's tail)
        // is not heard when playback goes on.
        if (hosted.isInUse() && hosted.playbackFormat)
        {
            const auto format = *hosted.playbackFormat;
            if (hosted.addUser (format))   // the rate and block size it keeps
                hosted.reset();
            hosted.removeUser();
            hosted.initialiseAgain (format);
            hosted.reset();
        }
        delete i;
    }
}

//==============================================================================
namespace
{
    // The block size of an export (and of renderWithCore).
    constexpr std::int64_t exportBlock = 512;

    // The song carve-core plays, from the model and the instances kept for
    // its plugins' model ids (ModelInstances).
    juce::var toCoreSong (const model::Song& song, double sampleRate, const Listening& listening,
                          juce::StringArray& skipped)
    {
        ModelInstances instances (song);
        return coreSongOf (song, sampleRate, listening, instances, skipped);
    }

    // One host for the process, as carve-core allows, pointed at the edit
    // whose song is loaded next: its create runs only while a song is
    // loaded (carve_engine_load, carve_analysis_new), on the message thread.
    // An instance keeps the playback flags it was made with.
    Host& theHost()
    {
        static Host host;
        return host;
    }

    // `preroll`: the silence an export's instruments run before the song
    // (Host::preroll); unset, what a render from the song's start runs.
    // carve-core's one host table, pointing at theHost(). Once, from
    // whichever thread gets here first.
    bool installHost (juce::String& error)
    {
        static std::mutex mutex;
        static CarveInstrumentHost table {};
        static bool installed = false;
        const std::lock_guard<std::mutex> lock (mutex);
        if (installed)
            return true;

        table = { &theHost(), create, prepare, render, destroy, latency, renderSidechain, locate };
        char err[512] {};
        if (carve_set_instrument_host (&table, err, sizeof (err)) != 0)
        {
            error = err;
            return false;
        }
        installed = true;
        return true;
    }

    // `host` set up for `song`, as a render other than playback has it.
    void pointHostAt (Host& host, const model::Song& song, double sampleRate, bool playback,
                      std::optional<std::int64_t> preroll)
    {
        host.song = song;
        host.tempo = std::make_shared<const TempoSequence> (tempoSequenceOf (song));
        host.sampleRate = sampleRate;
        host.playback = playback;
        // Playback goes on with what the last song left playing; anything
        // else starts with nothing.
        host.live = playback ? host.playbackLive : std::make_shared<LiveInstances>();
        // An export's preroll (RenderPreroll.h), plus the blocks tracktion's
        // renderer runs before even that (NodeRenderContext's
        // numPreRenderBlocks): everything an instrument hears before the song.
        const auto preRenderBlocks = (std::int64_t) (sampleRate / 2 / exportBlock + 1);
        host.preroll = preroll.value_or (getPrerollSamples ((int) exportBlock, sampleRate) + preRenderBlocks * exportBlock);
    }

    bool useHostFor (const model::Song& song, double sampleRate, juce::String& error, bool playback = false,
                     std::optional<std::int64_t> preroll = {})
    {
        pointHostAt (theHost(), song, sampleRate, playback, preroll);
        return installHost (error);
    }
}

std::optional<CoreRender> renderWithCore (const model::Song& song, double sampleRate, double lengthSeconds,
                                          juce::String& error, bool mastering)
{
    CoreRender result;
    const auto coreSong = toCoreSong (song, sampleRate, { {}, mastering }, result.skipped);
    // The song's singers have just prepared their notes (toCoreSong), and a
    // render started before they are synthesised has holes where they go.
    waitForVoiceRenders (song, 300000);

    if (! useHostFor (song, sampleRate, error))
        return std::nullopt;

    CarveEngineAudio* audio = nullptr;
    auto* engine = carve_engine_new (sampleRate, &audio);
    char err[512] {};
    // CARVE_DUMP_SONG=<file>: the song as carve-core is given it, to read.
    if (auto* dump = std::getenv ("CARVE_DUMP_SONG"))
        juce::File (juce::String::fromUTF8 (dump)).replaceWithText (juce::JSON::toString (coreSong));
    if (carve_engine_load (engine, juce::JSON::toString (coreSong, true).toRawUTF8(), err, sizeof (err)) != 0)
    {
        error = err;
        carve_engine_audio_free (audio);
        carve_engine_free (engine);
        return std::nullopt;
    }

    // The output lags the song by the effects' latency: render that much
    // more and drop it from the start, as tracktion's renderer does.
    const int latency = (int) carve_engine_latency (engine);
    const int length = (int) std::ceil (lengthSeconds * sampleRate);
    const int total = length + latency;
    juce::AudioBuffer<float> rendered (2, total);
    // Reaches the audio half with the song, at the start of the first block.
    carve_engine_set_playing (engine, 1);

    constexpr int block = (int) exportBlock;
    for (int at = 0; at < total; at += block)
        carve_engine_process (audio, rendered.getWritePointer (0, at), rendered.getWritePointer (1, at),
                              (uint32_t) std::min (block, total - at));

    result.audio.setSize (2, length);
    for (int ch = 0; ch < 2; ++ch)
        result.audio.copyFrom (ch, 0, rendered, ch, latency, length);

    carve_engine_audio_free (audio);
    carve_engine_free (engine);
    return result;
}

//==============================================================================
namespace
{
    // `coreSong` cut down to what a render of `included` tracks (tracktion's
    // tracksToDo) plays: a generator in it, or playing through a group in
    // it -- a group pulls in what feeds it, in tracktion's graph -- and the
    // busses in it. A send to a return left out goes; a sidechain on a track
    // left out hears nothing, as in tracktion. Without the master's
    // plugins, no master effects and the master fader at 0 dB.
    void keepOnly (juce::var& coreSong, const std::set<juce::String>& included, bool masterPlugins)
    {
        auto* root = coreSong.getDynamicObject();
        auto in = [&] (const juce::String& id) { return included.count (id) > 0; };

        juce::StringArray groups, returns;
        juce::Array<juce::var> keptGroups, keptReturns, keptTracks;
        for (const auto& group : *coreSong["groups"].getArray())
            if (in ("group:" + group["id"].toString()))
            {
                groups.add (group["id"].toString());
                keptGroups.add (group);
            }
        for (const auto& ret : *coreSong["returns"].getArray())
            if (in ("return:" + ret["id"].toString()))
            {
                returns.add (ret["id"].toString());
                keptReturns.add (ret);
            }
        for (const auto& track : *coreSong["tracks"].getArray())
        {
            const auto group = track["group"].toString();
            const bool kept = group.isNotEmpty() ? groups.contains (group) : in (track["id"].toString());
            if (! kept)
                continue;
            juce::Array<juce::var> sends;
            for (const auto& send : *track["sends"].getArray())
                if (returns.contains (send["to"].toString()))
                    sends.add (send);
            track.getDynamicObject()->setProperty ("sends", sends);
            keptTracks.add (track);
        }
        root->setProperty ("tracks", keptTracks);
        root->setProperty ("groups", keptGroups);
        root->setProperty ("returns", keptReturns);
        if (! masterPlugins)
        {
            root->setProperty ("masterEffects", juce::Array<juce::var>());
            root->setProperty ("masterVolumeDb", 0.0);
        }
    }

    // tracktion's tracksToDo by the names the song gives them: a
    // generator's id, "group:<id>" or "return:<id>".
    // Every track of `coreSong` by those names: an export of them all.
    std::set<juce::String> allTrackIdsOf (const juce::var& coreSong)
    {
        std::set<juce::String> ids;
        for (const auto& group : *coreSong["groups"].getArray())
            ids.insert ("group:" + group["id"].toString());
        for (const auto& ret : *coreSong["returns"].getArray())
            ids.insert ("return:" + ret["id"].toString());
        for (const auto& track : *coreSong["tracks"].getArray())
            ids.insert (track["id"].toString());
        return ids;
    }
}

std::set<juce::String> stemTrackIds (const model::Song& song, const juce::String& trackId)
{
    std::set<juce::String> ids { trackId };
    for (const auto& ret : song.getReturns())
        ids.insert ("return:" + ret.getId());
    return ids;
}

std::unique_ptr<CoreExport> CoreExport::prepare (const CoreExportRequest& params, const model::Song& song,
                                                 juce::String& error, const std::optional<Audition>& audition)
{
    const auto rate = params.sampleRate;
    juce::StringArray skipped;
    auto coreSong = toCoreSong (song, rate, { audition, params.mastering }, skipped);
    // The song's singers have just prepared their notes (toCoreSong), and a
    // render started before they are synthesised has holes where they go.
    waitForVoiceRenders (song, 300000);
    if (! skipped.isEmpty())
        juce::Logger::writeToLog ("Exported without what carve-core does not carry: " + skipped.joinIntoString ("; "));

    keepOnly (coreSong, params.tracks ? *params.tracks : allTrackIdsOf (coreSong), params.useMasterPlugins);
    if (params.checkNodesForAudio && coreSong["tracks"].getArray()->isEmpty())
    {
        error = TRANS ("Didn't find any audio to render");
        return nullptr;
    }

    // How tracktion's renderer starts (NodeRenderContext): pre-render
    // blocks before the range, the first half with the transport stopped,
    // the second playing the song -- here, carve-core playing from there,
    // and the instruments run through the first half as silence (with the
    // song's start, when that is later). Its blocks are on the same grid.
    const auto blockSize = (std::int64_t) juce::jmax (1, params.blockSize);
    const auto preRenderBlocks = (std::int64_t) (rate / 2 / (double) blockSize + 1);
    const auto start = toSamples (params.time.getStart(), rate);
    const auto playsFrom = start - preRenderBlocks / 2 * blockSize;
    const auto stoppedFor = (preRenderBlocks - preRenderBlocks / 2) * blockSize;
    if (! useHostFor (song, rate, error, false, stoppedFor + std::max<std::int64_t> (0, -playsFrom)))
        return nullptr;

    std::unique_ptr<CoreExport> out (new CoreExport());
    out->skipped = skipped;
    out->engine = carve_engine_new (rate, &out->audio);
    if (out->engine == nullptr)
    {
        error = "carve-core would not start";
        return nullptr;
    }
    char err[512] {};
    if (carve_engine_load (out->engine, juce::JSON::toString (coreSong, true).toRawUTF8(), err, sizeof (err)) != 0)
    {
        error = err;
        return nullptr;
    }

    // The file tracktion would write: the range and as much again as the
    // output lags, less that lag from the front (NodeRenderContext), from the
    // range's start -- before the song, silence.
    const auto latency = (std::int64_t) carve_engine_latency (out->engine);
    const auto seekTo = std::max<std::int64_t> (0, playsFrom);
    out->total = toSamples (params.time.getLength() + (double) latency / rate, rate)
                 - latency;
    out->toWrite = out->total;
    out->silentLeft = std::max<std::int64_t> (0, -start);
    // What carve-core plays before the range, then its output's lag.
    out->latencyLeft = std::max<std::int64_t> (0, start) - seekTo + latency;
    out->blockSize = (int) blockSize;
    const auto offGrid = (int) ((seekTo - playsFrom) % blockSize);
    out->nextBlock = offGrid > 0 ? (int) blockSize - offGrid : (int) blockSize;
    carve_engine_seek (out->engine, (double) seekTo / rate);
    carve_engine_set_playing (out->engine, 1);

    juce::StringPairArray metadata;
    // The start as tracktion's renderer stamps it (AudioFileUtils::addBWAVStartToMetadata).
    metadata.addArray (juce::WavAudioFormat::createBWAVMetadata ({}, "tracktion", {}, juce::Time::getCurrentTime(), start, {}));
    params.destFile.deleteFile();
    std::unique_ptr<juce::OutputStream> stream (params.destFile.createOutputStream());
    if (stream == nullptr)
    {
        error = TRANS ("Couldn't write to target file");
        return nullptr;
    }
    auto options = juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (32)
                       .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    for (int i = 0; i < metadata.size(); ++i)
        options = options.withMetadata (metadata.getAllKeys()[i], metadata.getAllValues()[i]);
    out->writer = juce::WavAudioFormat().createWriterFor (stream, options);
    if (out->writer == nullptr)
    {
        error = TRANS ("Couldn't write to target file");
        return nullptr;
    }
    out->block.setSize (2, (int) exportBlock);
    out->rendered.setSize (2, (int) blockSize);
    return out;
}

CoreExport::~CoreExport()
{
    writer.reset();
    carve_engine_audio_free (audio);
    carve_engine_free (engine);
}

bool CoreExport::renderNext()
{
    if (writer == nullptr)
        return true;

    const int n = (int) std::min<std::int64_t> (exportBlock, toWrite);
    if (n <= 0)
    {
        writer.reset();   // finishes the file
        progress = 1.0f;
        return true;
    }

    block.clear();
    const int silent = (int) std::min<std::int64_t> (n, silentLeft);
    silentLeft -= silent;
    // The rest from carve-core, once its output has caught up with the song.
    for (int done = silent; done < n;)
    {
        if (pending == 0)
        {
            const int len = std::exchange (nextBlock, blockSize);
            carve_engine_process (audio, rendered.getWritePointer (0), rendered.getWritePointer (1), (uint32_t) len);
            const int drop = (int) std::min<std::int64_t> (latencyLeft, len);
            latencyLeft -= drop;
            // Overlapping: memmove, not FloatVectorOperations::copy (memcpy).
            if (drop > 0)
                for (int ch = 0; ch < 2; ++ch)
                    std::memmove (rendered.getWritePointer (ch), rendered.getReadPointer (ch, drop), sizeof (float) * (size_t) (len - drop));
            pending = len - drop;
            continue;
        }
        const int take = std::min (pending, n - done);
        for (int ch = 0; ch < 2; ++ch)
        {
            block.copyFrom (ch, done, rendered, ch, 0, take);
            std::memmove (rendered.getWritePointer (ch), rendered.getReadPointer (ch, take), sizeof (float) * (size_t) (pending - take));
        }
        pending -= take;
        done += take;
    }

    if (! writer->writeFromAudioSampleBuffer (block, 0, n))
    {
        error = TRANS ("Couldn't write to target file");
        writer.reset();
        return true;
    }
    toWrite -= n;
    progress = total > 0 ? (float) (total - toWrite) / (float) total : 1.0f;
    return false;
}

//==============================================================================
std::unique_ptr<CoreAnalysis> CoreAnalysis::prepare (const model::Song& song, double sampleRate, juce::String& error,
                                                     bool mastering)
{
    std::unique_ptr<CoreAnalysis> analysis (new CoreAnalysis());
    const auto coreSong = toCoreSong (song, sampleRate, { {}, mastering }, analysis->skipped);
    // The song's singers have just prepared their notes (toCoreSong), and a
    // render started before they are synthesised has holes where they go.
    waitForVoiceRenders (song, 300000);

    if (! useHostFor (song, sampleRate, error))
        return nullptr;

    char err[512] {};
    analysis->handle = carve_analysis_new (juce::JSON::toString (coreSong, true).toRawUTF8(), err, sizeof (err));
    if (analysis->handle == nullptr)
    {
        error = err;
        return nullptr;
    }
    return analysis;
}

CoreAnalysis::~CoreAnalysis()
{
    carve_analysis_free (handle);
}

std::optional<juce::String> CoreAnalysis::run (juce::String& error)
{
    char err[512] {};
    auto* json = carve_analysis_run (handle, err, sizeof (err));
    if (json == nullptr)
    {
        error = err;
        return std::nullopt;
    }
    auto report = juce::String::fromUTF8 (json);
    carve_string_free (json);
    return report;
}

//==============================================================================
struct CorePreview::Own
{
    Host host;
};

CorePreview::CorePreview() : own (std::make_unique<Own>()) {}

CorePreview::Request CorePreview::request (const model::Song& song, const juce::String& effectId,
                                           const juce::String& overlayTrackId)
{
    // A copy, with the effect switched on: a bypassed one is not in the song
    // carve-core reads at all.
    const model::Song copy (song.state.createCopy());
    forEachEffect (copy, [&effectId] (model::Effect effect)
    {
        if (effect.getId() == effectId)
            effect.setEnabled (true, nullptr);
    });

    juce::StringArray skipped;
    auto coreSong = toCoreSong (copy, sampleRate, { {}, true }, skipped);

    // External plugins stay out: the instance playback plays is the only
    // one there is (LiveShared), and a render beside it would run it on
    // another thread at another rate. Their tracks are silent here, their
    // effects pass the sound through.
    const auto hosted = [] (const juce::String& key)
    { return plugins::LiveShared::findObject<plugins::HostedInstance> (key) != nullptr; };
    std::set<juce::String> externalGenerators, externalEffects;
    for (const auto& generator : copy.getGenerators())
        if (hosted (plugins::LiveShared::instrumentKey (generator.getId())))
            externalGenerators.insert (generator.getId());
    forEachEffect (copy, [&externalEffects, &hosted] (model::Effect effect)
    {
        if (hosted (plugins::LiveShared::effectKey (effect.getId())))
            externalEffects.insert (effect.getId());
    });
    const auto withoutExternal = [&externalEffects] (const juce::var& effects)
    {
        juce::Array<juce::var> kept;
        if (const auto* list = effects.getArray())
            for (const auto& spec : *list)
                if (externalEffects.count (spec["effect"].toString()) == 0)
                    kept.add (spec);
        return juce::var (kept);
    };
    if (auto* object = coreSong.getDynamicObject())
    {
        for (const auto* list : { "tracks", "groups", "returns" })
            if (auto* items = object->getProperty (list).getArray())
                for (auto& item : *items)
                    if (auto* o = item.getDynamicObject())
                    {
                        o->setProperty ("effects", withoutExternal (o->getProperty ("effects")));
                        if (juce::String (list) == "tracks"
                            && externalGenerators.count (o->getProperty ("id").toString()) > 0)
                            o->setProperty ("instrument", juce::JSON::parse ("{\"type\": \"silence\"}"));
                    }
        object->setProperty ("masterEffects", withoutExternal (object->getProperty ("masterEffects")));
    }

    Request r;
    r.coreSong = juce::JSON::toString (coreSong, true);
    r.effectId = effectId;
    r.overlayTrackId = overlayTrackId;
    r.song = copy;
    // Handed their queued notes here (only the message thread does that),
    // so a worker need only wait for them.
    r.hasSingers = ! waitForVoiceRenders (copy, 0);
    return r;
}

bool CorePreview::singersReady (const Request& r, int timeoutMs)
{
    return ! r.hasSingers || r.song == std::nullopt || waitForVoiceRenders (*r.song, timeoutMs);
}

std::unique_ptr<CorePreview> CorePreview::prepare (const Request& r, juce::String& error)
{
    if (r.song == std::nullopt || ! installHost (error))
        return nullptr;

    std::unique_ptr<CorePreview> preview (new CorePreview());
    pointHostAt (preview->own->host, *r.song, sampleRate, false, std::nullopt);

    // The instruments carve_preview_new makes on this thread are this
    // preview's host's, whatever the message thread does with theHost().
    ownHost = &preview->own->host;
    char err[512] {};
    preview->handle = carve_preview_new (r.coreSong.toRawUTF8(), r.effectId.toRawUTF8(), r.overlayTrackId.toRawUTF8(),
                                         err, sizeof (err));
    ownHost = nullptr;
    if (preview->handle == nullptr)
    {
        error = err;
        return nullptr;
    }
    return preview;
}

std::unique_ptr<CorePreview> CorePreview::prepare (const model::Song& song, const juce::String& effectId,
                                                   const juce::String& overlayTrackId, juce::String& error)
{
    const auto r = request (song, effectId, overlayTrackId);
    singersReady (r, 300000);
    return prepare (r, error);
}

CorePreview::~CorePreview()
{
    carve_preview_free (handle);
}

std::optional<CorePreview::Signals> CorePreview::run (juce::String& error, double fromSeconds, double toSeconds,
                                                      const std::atomic<std::int32_t>* cancel)
{
    static_assert (sizeof (std::atomic<std::int32_t>) == sizeof (std::int32_t)
                   && std::atomic<std::int32_t>::is_always_lock_free);
    const auto toSample = [] (double seconds) { return (std::uint64_t) std::llround (std::max (0.0, seconds) * sampleRate); };
    char err[512] {};
    if (carve_preview_run (handle, toSample (fromSeconds), toSample (toSeconds),
                           cancel != nullptr ? reinterpret_cast<const std::int32_t*> (cancel) : nullptr,
                           err, sizeof (err)) != 0)
    {
        error = err;
        return std::nullopt;
    }

    Signals signals;
    for (int which = 0; which < 2; ++which)
    {
        const float* data = nullptr;
        size_t length = 0;
        std::uint64_t start = 0;
        if (carve_preview_signal (handle, which, &data, &length, &signals.sampleRate, &start) != 0)
        {
            error = "the preview kept nothing";
            return std::nullopt;
        }
        signals.start = (std::int64_t) start;
        (which == 0 ? signals.input : signals.overlay).assign (data, data + length);
    }
    return signals;
}

std::int64_t effectPreviewKey (const juce::ValueTree& songState, const juce::String& effectId,
                               const juce::String& overlayTrackId)
{
    auto copy = songState.createCopy();
    forEachEffect (model::Song (copy), [&effectId] (model::Effect effect)
    {
        if (effect.getId() != effectId)
            return;
        // Its settings and whether it is on: what it does, not what it hears.
        effect.state.removeAllChildren (nullptr);
        effect.state.removeProperty (model::ids::enabled, nullptr);
        effect.state.removeProperty (model::ids::state, nullptr);
    });
    return (juce::String (copy.toXmlString()) + "\n" + overlayTrackId).hashCode64();
}

CoreAnalysis::Dry::~Dry()
{
    carve_dry_free (handle);
}

bool CoreAnalysis::Dry::track (size_t index, std::vector<float>& left, std::vector<float>& right) const
{
    size_t length = 0;
    if (carve_dry_length (handle, index, &length) != 0)
        return false;
    left.resize (length);
    right.resize (length);
    return carve_dry_read (handle, index, 0, left.data(), right.data(), length) == 0;
}

size_t CoreAnalysis::Dry::bytes() const
{
    return carve_dry_bytes (handle);
}

void CoreAnalysis::captureDry()
{
    carve_analysis_capture_dry (handle);
}

std::shared_ptr<CoreAnalysis::Dry> CoreAnalysis::takeDry()
{
    auto* dry = carve_analysis_take_dry (handle);
    return dry == nullptr ? nullptr : std::make_shared<Dry> (dry);
}

bool CoreAnalysis::replayDry (std::shared_ptr<Dry> dry, juce::String& error)
{
    char err[512] {};
    if (dry == nullptr || carve_analysis_replay_dry (handle, dry->handle, err, sizeof (err)) != 0)
    {
        error = dry == nullptr ? juce::String ("no dry signals") : juce::String (err);
        return false;
    }
    replaying = std::move (dry);
    return true;
}

int CoreAnalysis::replayChanged (std::shared_ptr<Dry> dry, const std::vector<bool>& changed, juce::String& error)
{
    if (dry == nullptr)
    {
        error = "no dry signals";
        return -1;
    }
    std::vector<uint8_t> marks (changed.size());
    for (size_t i = 0; i < changed.size(); ++i)
        marks[i] = changed[i] ? 1 : 0;
    char err[512] {};
    const auto redone = carve_analysis_replay_changed (handle, dry->handle, marks.data(), marks.size(), err, sizeof (err));
    if (redone < 0)
    {
        error = juce::String (err);
        return -1;
    }
    replaying = std::move (dry);
    return redone;
}

bool CoreAnalysis::stem (size_t index, const float*& left, const float*& right, size_t& length) const
{
    return carve_analysis_stem (handle, index, &left, &right, &length) == 0;
}


//==============================================================================
CorePlayback::CorePlayback (juce::AudioDeviceManager& d)
    : devices (d)
{
}

std::unique_ptr<CorePlayback> CorePlayback::start (juce::AudioDeviceManager& devices, juce::String& error)
{
    auto* device = devices.getCurrentAudioDevice();
    if (device == nullptr)
    {
        error = "no audio device";
        return nullptr;
    }

    std::unique_ptr<CorePlayback> playback (new CorePlayback (devices));
    if (! playback->open (device->getCurrentSampleRate(), error))
        return nullptr;
    return playback;
}

CorePlayback::~CorePlayback()
{
    stopTimer();
    cancelPendingUpdate();
    close();
    theHost().playing = false;
}

bool CorePlayback::open (double sampleRate, juce::String& error)
{
    rate = sampleRate;
    deviceRate = sampleRate;
    engine = carve_engine_new (sampleRate, &audio);
    if (engine == nullptr)
    {
        error = "carve-core would not start";
        return false;
    }
    if (! suspended)
        devices.addAudioCallback (this);
    return true;
}

void CorePlayback::setSuspended (bool shouldBeSuspended)
{
    if (shouldBeSuspended == suspended)
        return;
    suspended = shouldBeSuspended;
    if (suspended)
    {
        stop();
        timerCallback();   // guide notes let go now, not into a device gone quiet
        // Once this returns, the callback is not running and will not run.
        devices.removeAudioCallback (this);
    }
    else
    {
        devices.addAudioCallback (this);
    }
}

void CorePlayback::close()
{
    // Off the device first: once removeAudioCallback returns, the callback
    // is not running and will not run again, so its half can go.
    devices.removeAudioCallback (this);
    carve_engine_free (engine);
    carve_engine_audio_free (audio);
    engine = nullptr;
    audio = nullptr;
}

bool CorePlayback::load (const model::Song& songToPlay, juce::String& error, const Listening& listenTo)
{
    song = songToPlay;
    listening = listenTo;
    if (engine == nullptr)
    {
        error = "carve-core is not running";
        return false;
    }

    juce::StringArray left;
    const auto coreSong = toCoreSong (songToPlay, rate, listening, left);
    if (! useHostFor (songToPlay, rate, error, true))
        return false;

    char err[512] {};
    if (carve_engine_load (engine, juce::JSON::toString (coreSong, true).toRawUTF8(), err, sizeof (err)) != 0)
    {
        error = err;
        return false;
    }
    skipped = left;
    return true;
}

void CorePlayback::play()
{
    playing = true;
    theHost().playing = true;
    plugins::UtauSinger::setTransportPlaying (true);
    carve_engine_set_playing (engine, 1);
}

void CorePlayback::stop()
{
    playing = false;
    theHost().playing = false;
    plugins::UtauSinger::setTransportPlaying (false);
    carve_engine_set_playing (engine, 0);
}

void CorePlayback::setPosition (double seconds)
{
    renderedBeforeMove = carve_engine_position (engine);
    movedTo = std::max (0.0, seconds);
    carve_engine_seek (engine, *movedTo);
}

double CorePlayback::getPosition()
{
    // Also frees what the device let go of (a replaced song's instruments).
    const auto rendered = carve_engine_position (engine);
    // Until the device has rendered since a position was set, the one set:
    // a bar stepped twice in a row steps from where the first put it.
    if (movedTo && juce::exactlyEqual (rendered, renderedBeforeMove))
        return *movedTo;
    movedTo.reset();
    return rendered;
}

bool CorePlayback::playLive (const juce::String& generatorId, int note, int velocity)
{
    return engine != nullptr && carve_engine_live_note (engine, generatorId.toRawUTF8(), note, velocity) == 0;
}

void CorePlayback::playGuideNote (const juce::String& generatorId, int note, int velocity)
{
    // The ones before end first (as stopOtherFirst does for MainComponent's
    // tracktion guide notes).
    timerCallback();
    const auto key = juce::jlimit (0, 127, note);
    if (playLive (generatorId, key, juce::jlimit (1, 127, velocity)))
        guideNotes.emplace_back (generatorId, key);
    startTimer (100);
}

std::optional<std::pair<float, float>> CorePlayback::takePeaks (const juce::String& id, const void* reader)
{
    float left = 0.0f, right = 0.0f;
    if (engine == nullptr || carve_engine_take_peaks (engine, id.toRawUTF8(), &left, &right) != 0)
        return std::nullopt;

    // The fresh peaks go to every reader of this id, so none of them misses
    // what another took first.
    auto& readers = peaksByReader[id];
    readers.try_emplace (reader, 0.0f, 0.0f);
    for (auto& [who, peaks] : readers)
        peaks = { std::max (peaks.first, left), std::max (peaks.second, right) };
    return std::exchange (readers[reader], { 0.0f, 0.0f });
}

void CorePlayback::timerCallback()
{
    stopTimer();
    for (const auto& [generatorId, note] : guideNotes)
        playLive (generatorId, note, 0);
    guideNotes.clear();
}

int CorePlayback::getLatencySamples() const
{
    return engine != nullptr ? (int) carve_engine_latency (engine) : 0;
}

void CorePlayback::setLoop (bool shouldLoop, double start, double end)
{
    if (shouldLoop == looping && juce::exactlyEqual (start, loopStart) && juce::exactlyEqual (end, loopEnd))
        return;
    looping = shouldLoop;
    loopStart = start;
    loopEnd = end;
    carve_engine_set_loop (engine, shouldLoop ? 1 : 0, start, end);
}

void CorePlayback::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    spare.assign ((size_t) juce::jmax (1, device->getCurrentBufferSizeSamples()) * 2, 0.0f);
    deviceRate = device->getCurrentSampleRate();
    if (! juce::exactlyEqual (deviceRate.load(), rate))
        triggerAsyncUpdate();
}

void CorePlayback::handleAsyncUpdate()
{
    const auto newRate = deviceRate.load();
    if (juce::exactlyEqual (newRate, rate) || newRate <= 0.0)
        return;

    // The song's place in seconds survives the new rate; its instruments are
    // made again for it.
    const auto at = getPosition();
    const bool wasPlaying = playing;
    close();
    juce::String error;
    if (! open (newRate, error))
    {
        DBG ("carve-core playback: " << error);
        return;
    }
    if (song)
        load (*song, error, listening);
    const bool wasLooping = std::exchange (looping, false);
    setLoop (wasLooping, loopStart, loopEnd);
    setPosition (at);
    if (wasPlaying)
        play();
}

void CorePlayback::audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                                     int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    CARVE_REALTIME_SCOPE;
    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputs[ch], numSamples);

    // Made for another rate: silent until it is made again (handleAsyncUpdate).
    if (audio == nullptr || numOutputs < 1 || outputs[0] == nullptr || ! juce::exactlyEqual (deviceRate.load(), rate))
        return;

    float* right = numOutputs > 1 && outputs[1] != nullptr ? outputs[1] : nullptr;
    if (right == nullptr)
    {
        if ((size_t) numSamples > spare.size())
            return;
        right = spare.data();
    }
    carve_engine_process (audio, outputs[0], right, (uint32_t) numSamples);
}

} // namespace carve::sync
