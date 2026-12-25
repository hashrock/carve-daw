#include "CoreRender.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <utility>
#include <map>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>
#include <mutex>
#include <set>
#include <type_traits>

#include "base/RealtimeScope.h"
#include "carve_effects.h"
#include "carve_engine.h"
#include "carve_song.h"
#include "InstrumentTypes.h"
#include "CoreSong.h"
#include "plugins/BreakPlugin.h"
#include "plugins/CorePlugin.h"
#include "plugins/LiveShared.h"
#include "plugins/NoteMonitorKernel.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/SfzPlugin.h"
#include "plugins/UtauSinger.h"
#include "SongPlugins.h"
#include "plugins/VocalModelSinger.h"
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
    // A native effect's meter ring (CarveMeterRing, carve_engine.h) as this
    // side reads it: the same layout, every member atomic, as carve-core
    // writes it (carve-core/src/native.rs).
    struct MeterRing
    {
        std::atomic<std::uint64_t> written { 0 };
        std::array<std::atomic<std::uint32_t>, CARVE_METER_RECORDS> counts {};
        std::array<std::array<std::atomic<float>, CARVE_METER_VALUES>, CARVE_METER_RECORDS> values {};
    };
    static_assert (sizeof (MeterRing) == sizeof (CarveMeterRing) && alignof (MeterRing) == alignof (CarveMeterRing));
    static_assert (offsetof (MeterRing, counts) == offsetof (CarveMeterRing, counts)
                   && offsetof (MeterRing, values) == offsetof (CarveMeterRing, values));
    static_assert (std::atomic<std::uint64_t>::is_always_lock_free && std::atomic<float>::is_always_lock_free);
    static_assert (CARVE_METER_VALUES == plugins::maxNativeMeters);

    // A drum kit's pads (NoteMonitorKernel::Shared) as carve-core writes
    // them for a native instrument: CarveNoteMonitor, every member atomic.
    using NoteMonitor = plugins::NoteMonitorKernel::Shared;
    static_assert (std::is_standard_layout_v<NoteMonitor> && sizeof (NoteMonitor) == sizeof (CarveNoteMonitor)
                   && offsetof (NoteMonitor, hitCounts) == offsetof (CarveNoteMonitor, hits)
                   && offsetof (NoteMonitor, held) == offsetof (CarveNoteMonitor, held));
    static_assert (sizeof (std::atomic<std::uint32_t>) == 4 && sizeof (std::atomic<bool>) == 1
                   && std::atomic<bool>::is_always_lock_free && std::atomic<std::uint32_t>::is_always_lock_free);

    // The UTAU singer's snippets as carve-core reads them for a native
    // singer: its table (CarveSnippetTable) and each snippet's head
    // (CarveSnippetHead), every flag and count atomic.
    using SnippetHead = plugins::UtauKernel::SnippetHead;
    using SnippetTable = plugins::UtauKernel::Shared::NativeTable;
    static_assert (std::is_standard_layout_v<SnippetHead> && sizeof (SnippetHead) == sizeof (CarveSnippetHead)
                   && offsetof (SnippetHead, ready) == offsetof (CarveSnippetHead, ready)
                   && offsetof (SnippetHead, playing) == offsetof (CarveSnippetHead, playing)
                   && offsetof (SnippetHead, data) == offsetof (CarveSnippetHead, audio)
                   && offsetof (SnippetHead, frames) == offsetof (CarveSnippetHead, frames)
                   && offsetof (SnippetHead, rate) == offsetof (CarveSnippetHead, sample_rate)
                   && offsetof (SnippetHead, hz) == offsetof (CarveSnippetHead, hz));
    static_assert (std::is_standard_layout_v<SnippetTable> && sizeof (SnippetTable) == sizeof (CarveSnippetTable)
                   && offsetof (SnippetTable, slots) == offsetof (CarveSnippetTable, slots)
                   && offsetof (SnippetTable, count) == offsetof (CarveSnippetTable, count)
                   && offsetof (SnippetTable, headOffset) == offsetof (CarveSnippetTable, head_offset)
                   && offsetof (SnippetTable, live) == offsetof (CarveSnippetTable, live));
    static_assert (sizeof (std::atomic<int>) == 4 && std::atomic<int>::is_always_lock_free
                   && sizeof (std::atomic<const SnippetHead*>) == sizeof (void*)
                   && std::atomic<const SnippetHead*>::is_always_lock_free);

    // The Modelled Voice's plans and live lyric as carve-core reads them for
    // a native singer: its table (CarvePlanTable), each plan's head
    // (CarvePlanHead) and the lyric (CarveLiveLyric, its moras byte for
    // byte).
    using PlanHead = plugins::VocalModelKernel::PlanHead;
    using PlanTable = plugins::VocalModelKernel::Shared::NativeTable;
    using LiveLyric = plugins::VocalModelKernel::LiveLyric;
    using Mora = voice::vocal::Mora;
    static_assert (std::is_standard_layout_v<PlanHead> && sizeof (PlanHead) == sizeof (CarvePlanHead)
                   && offsetof (PlanHead, first) == offsetof (CarvePlanHead, events)
                   && offsetof (PlanHead, count) == offsetof (CarvePlanHead, count)
                   && offsetof (PlanHead, leadSec) == offsetof (CarvePlanHead, lead_sec));
    static_assert (std::is_standard_layout_v<PlanTable> && sizeof (PlanTable) == sizeof (CarvePlanTable)
                   && offsetof (PlanTable, slots) == offsetof (CarvePlanTable, slots)
                   && offsetof (PlanTable, count) == offsetof (CarvePlanTable, count)
                   && offsetof (PlanTable, headOffset) == offsetof (CarvePlanTable, head_offset)
                   && offsetof (PlanTable, live) == offsetof (CarvePlanTable, live));
    static_assert (std::is_standard_layout_v<LiveLyric> && sizeof (LiveLyric) == sizeof (CarveLiveLyric)
                   && offsetof (LiveLyric, serial) == offsetof (CarveLiveLyric, serial)
                   && offsetof (LiveLyric, count) == offsetof (CarveLiveLyric, count)
                   && offsetof (LiveLyric, moras) == offsetof (CarveLiveLyric, moras));
    static_assert (std::is_standard_layout_v<Mora> && sizeof (Mora) == sizeof (CarveMora)
                   && offsetof (Mora, c) == offsetof (CarveMora, c) && offsetof (Mora, pal) == offsetof (CarveMora, pal)
                   && offsetof (Mora, v) == offsetof (CarveMora, v) && offsetof (Mora, en) == offsetof (CarveMora, en)
                   && offsetof (Mora, nPre) == offsetof (CarveMora, n_pre) && offsetof (Mora, nCoda) == offsetof (CarveMora, n_coda)
                   && offsetof (Mora, pre) == offsetof (CarveMora, pre) && offsetof (Mora, coda) == offsetof (CarveMora, coda)
                   && offsetof (Mora, v2) == offsetof (CarveMora, v2) && offsetof (Mora, stress) == offsetof (CarveMora, stress)
                   && offsetof (Mora, cont) == offsetof (CarveMora, cont) && sizeof (bool) == 1);
    static_assert (sizeof (std::atomic<const PlanHead*>) == sizeof (void*) && std::atomic<const PlanHead*>::is_always_lock_free
                   && sizeof (std::atomic<const LiveLyric*>) == sizeof (void*) && std::atomic<const LiveLyric*>::is_always_lock_free);

    struct Host;

    // What one of Carve's effects or instruments carve-core plays itself is
    // bound to (bind): its knobs, read live from its tree (and an
    // instrument's switches), and in playback, where its window reads them,
    // its meters.
    struct NativeBinding
    {
        Host* host = nullptr;
        std::unique_ptr<plugins::LiveParameters> parameters;
        std::unique_ptr<plugins::LiveInputs> inputs;
        const plugins::NativePlugin* type = nullptr;
        juce::String modelKey;               // the plugin's model id, for its Shared (LiveShared)
        std::unique_ptr<MeterRing> meters;   // playback only
        std::uint64_t read = 0;              // meter reports taken so far
        std::shared_ptr<NoteMonitor> notes;  // playback's pads, for a drum kit
        std::shared_ptr<const void> shared;  // the Shared it reads from (NativePlugin::fromShared)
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
        // Playback (CorePlayback) rather than an export: the plugins are the
        // ones the user is playing and editing, so they are not reset,
        // primed, switched to non-realtime or deinitialised, and they are
        // told whether the transport runs rather than that they render.
        bool playback = false;
        std::atomic<bool> playing { false };
        // The song loaded next resets the sound (CorePlayback::resetSound).
        bool resetHosted = false;
        std::vector<std::shared_ptr<plugins::HostedInstance>> hostedToReset;   // the external plugins it has

        // Playback's native effects, whose meters CorePlayback hands their
        // windows (publishNativeMeters). Bound and let go of on the message
        // thread, as songs are loaded and the ones they replace freed; the
        // lock is for a host whose engine is used from another thread.
        std::mutex bindingsLock;
        std::vector<NativeBinding*> bindings;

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

        std::shared_ptr<const TempoSequence> tempo;
        std::optional<TempoSequence::Position> tempoPosition;

        double sampleRate = 48000.0;
        std::vector<juce::MidiMessage> midi;
        std::int64_t position = 0;   // samples rendered: the edit time of the next block
        bool effect = false;         // processes the block in place, rather than writing it
        bool primed = false;         // started over for the render (prime)
        bool hearsSidechain = false;          // the song gives it a sidechain source
        std::vector<plugins::SidechainWire> wires;   // a core plugin's, from its tree
        juce::AudioBuffer<float> sidechain;   // the channels a sidechained effect processes
        std::vector<juce::MidiMessage> subMidi;   // a sub-block's share of `midi`
        int subBlock = 0;                     // samples per automation read; 0 the whole block
        // Samples the plugin's edit time trails the song by: an
        // instrument's own latency, an effect's what carve-core says
        // (setDelay), which works it out as tracktion's graph did.
        std::int64_t shift = 0;
        juce::String logAs;          // CARVE_LOG_MIDI: the generator id its MIDI is logged under

        // A drum kit's instrument played here (hosted: CARVE_HOSTED_INSTRUMENTS),
        // in playback: what counts the notes it is handed for the kit's pads
        // to light (NoteMonitorKernel), in the Shared kept for the generator
        // (LiveShared::monitorKey). A native one's are counted by carve-core
        // (bind).
        std::shared_ptr<plugins::NoteMonitorKernel::Shared> monitorShared;
        std::optional<plugins::NoteMonitorKernel> monitor;
        const Host* host = nullptr;  // the host it was made by, for whether the song plays
        // Made for playback, not an export or an analysis: what its host
        // was set up for when it was made.
        bool playback = false;
        bool panicFirst = false;     // silences the external plugin before its first block (resetSound)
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
            const auto range = kernels::automationRangeOf (info, points, [] (const auto& point) { return point.value; });
            auto stream = std::make_unique<plugins::AutomationStream> (std::move (points), range);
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

    // `context` is the Host of the engine making the instance (CoreHost):
    // playback, an export, an analysis and a preview each have their own.
    void* create (void* context, const char* specJson, char*, size_t)
    {
        auto& host = *static_cast<Host*> (context);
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
                // generator's, not its tree's. (Played natively, they reach
                // carve-core in the song, as the instrument's patch.)
                if (! host.playback && ! instance->effect)
                    if (auto generator = host.song->findGenerator (generatorId))
                    {
                        plugins::setSamplerSounds (*instance->core, samplerSoundsOf (*generator));
                        plugins::setSoundFontSource (*instance->core, generator->getSoundFontFile(),
                                                     generator->getSoundFontBank(), generator->getSoundFontProgram());
                        plugins::setSfzSource (*instance->core, generator->getSfzFile());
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
        instance->primed = host.playback;   // playback starts where it is
        instance->host = &host;
        instance->playback = host.playback;
        instance->panicFirst = host.resetHosted;
        if (host.resetHosted && instance->hosted != nullptr)
            host.hostedToReset.push_back (instance->hosted);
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
        // That is not for any file's sake but so that what playback left in
        // the plugin -- the same instance -- is not in the render. Carve's
        // own plugins are the render's own, prepared afresh.
        if (i.hosted != nullptr)
        {
            if (i.enabled)
                i.hosted->startOver();
            else
                i.hosted->takeStartOverPending();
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
    // this is where the count already is -- after prime, as render would
    // have started the plugin over first.
    void locate (void* instance, std::int64_t sample)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (hasPlugin (i) && ! i.primed)
            prime (i);
        i.position = sample;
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
        // Here rather than as the song is handed over: the song before it may
        // still strike a note until this one takes its place. Asked of a
        // plugin switched off too, for when it is switched on.
        if (std::exchange (i.panicFirst, false))
            i.hosted->panic();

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
        const auto adjust = (double) -i.shift / i.sampleRate;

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
    void prepareCommon (Instance& i, double sampleRate)
    {
        // shouldUseFineGrainAutomation: automation (curves or modifiers)
        // makes tracktion read a plugin's parameters every 128 samples.
        if (i.isAutomated())
        {
            i.subBlock = std::max (128, 128 * juce::roundToInt (sampleRate / 44100.0));
            i.subMidi.reserve (1024);
        }

        // Nothing reaches a generator's track before its instrument; an
        // effect is told how late its input is (setDelay).
        if (! i.effect)
            i.shift = i.latencySamples();

        // The rest is audio, and waits for the first block (prime): this
        // runs on the message thread, which a mix analysis must not hold up
        // for what can take a few hundred milliseconds of rendering.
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
        if (! hasPlugin (i))
            return;
        i.midi.reserve (1024);
        if (i.effect && i.hearsSidechain)
            i.sidechain.setSize (sidechainChannels (i), (int) maxBlock);
        if (i.core != nullptr)
            prepareCore (i, sampleRate, maxBlock);
        else
            prepareHosted (i, sampleRate, maxBlock);
        prepareCommon (i, sampleRate);
    }

    uint32_t latency (void* instance)
    {
        return (uint32_t) static_cast<Instance*> (instance)->latencySamples (false);
    }

    // Only an external plugin is someone else's code, let allocate on the
    // audio thread. Carve's own (a kernel, often carve-core's DSP again
    // through carve_fx_*) stays under carve-core's allocation check, and a
    // missing plugin does nothing that could allocate.
    int external (void* instance)
    {
        return static_cast<Instance*> (instance)->hosted != nullptr ? 1 : 0;
    }

    // How late the effect's input is, from carve-core, which works it out
    // from the song it plays (carve-core/src/player.rs): stored for the
    // blocks to come. On the audio thread when a new song takes a playing
    // effect over.
    void setDelay (void* instance, std::int64_t samples)
    {
        static_cast<Instance*> (instance)->shift = samples;
    }

    // One of Carve's effects or instruments that carve-core plays itself
    // ({ "type": "native", ... }; an instrument's names no effect): its
    // knobs as its tree holds them, kept in step with the tree, an
    // instrument's switches likewise, and in playback a ring for its meters.
    // Null when the song has no such plugin (carve-core passes the sound
    // through, or for an instrument plays silence). Where carve-core makes
    // its plugins: off the audio thread.
    void* bind (void* context, const char* specJson, CarveNativeBinding* out)
    {
        auto& host = *static_cast<Host*> (context);
        if (! host.song)
            return nullptr;
        const auto spec = juce::JSON::parse (juce::String::fromUTF8 (specJson));
        const juce::String generatorId = spec["generator"];
        const juce::String busId = spec["bus"];
        const juce::String effectId = spec["effect"];
        const bool instrument = effectId.isEmpty();
        ModelInstances instances (*host.song);
        const auto found = instrument ? instances.instrument (generatorId)
                                      : instances.effect (busId.isNotEmpty() ? busId : generatorId, effectId);
        const auto type = found.state[model::ids::type].toString();
        // The type carve-core was told, whatever this side would say now.
        const auto* native = ! found.state.isValid() || type != spec["plugin"].toString() ? nullptr
                           : instrument ? plugins::nativeInstrument (type) : plugins::nativeEffect (type);
        if (native == nullptr || found.hosted != nullptr)
            return nullptr;

        auto binding = std::make_unique<NativeBinding>();
        binding->host = &host;
        binding->parameters = std::make_unique<plugins::LiveParameters> (found.state, plugins::corePluginParameters (type));
        if (native->liveInputs != nullptr)
            binding->inputs = native->liveInputs (found.state);
        binding->type = native;
        binding->modelKey = found.key;
        if (host.playback && native->hasMeters)
            binding->meters = std::make_unique<MeterRing>();

        // carve-core reads the atomics as the bits of floats.
        out->values = reinterpret_cast<const float*> (binding->parameters->data());
        out->num_values = binding->parameters->size();
        out->playing = host.playback ? &host.playing : nullptr;
        out->rendering = host.playback ? 0 : 1;
        out->meters = reinterpret_cast<CarveMeterRing*> (binding->meters.get());
        out->inputs = binding->inputs != nullptr ? reinterpret_cast<const float*> (binding->inputs->data()) : nullptr;
        out->num_inputs = binding->inputs != nullptr ? binding->inputs->size() : 0;

        // What its Shared holds that is set outside its tree (the UTAU
        // singer's Gain and snippets), kept alive with the binding.
        if (native->fromShared != nullptr)
        {
            auto from = native->fromShared (found.key);
            binding->shared = std::move (from.keepAlive);
            if (from.inputs != nullptr)
            {
                out->inputs = reinterpret_cast<const float*> (from.inputs);
                out->num_inputs = from.numInputs;
            }
            out->snippets = static_cast<const CarveSnippetTable*> (from.snippets);
            out->plans = static_cast<const CarvePlanTable*> (from.plans);
        }

        // A drum kit's pads light from the notes its instrument is handed,
        // in playback: counted by carve-core into the Shared kept for the
        // generator, which its window reads. A new instrument starts with
        // nothing held (as NoteMonitorKernel did).
        if (instrument && host.playback)
            if (const auto generator = host.song->findGenerator (generatorId); generator && generator->hasPads())
            {
                binding->notes = plugins::LiveShared::obtain<plugins::NoteMonitorKernel> (plugins::LiveShared::monitorKey (generatorId));
                binding->notes->releaseAll();
                out->notes = reinterpret_cast<CarveNoteMonitor*> (binding->notes.get());
            }
        if (binding->meters != nullptr)
        {
            const std::scoped_lock lock (host.bindingsLock);
            host.bindings.push_back (binding.get());
        }
        return binding.release();
    }

    // What a native instrument's patch names, lent to carve-core (carve-
    // core/src/instruments/hosted.rs, lend_audio and lend_font): a sound
    // file's audio as readSamplerFile decoded it, an SF2 font as Font::load
    // read it -- each shared with whatever else holds it (the window's
    // Shared, another track playing the same file) -- kept alive by the
    // handle until carve-core gives it back (release). Off the audio thread.
    using Lent = std::shared_ptr<const void>;

    void* lendAudio (void*, const char* path, CarveLentAudio* out)
    {
        auto audio = plugins::readSamplerFile (juce::File (juce::String::fromUTF8 (path)));
        if (audio == nullptr)
            return nullptr;
        const auto& buffer = audio->buffer;
        out->left = buffer.getReadPointer (0);
        out->right = buffer.getReadPointer (buffer.getNumChannels() > 1 ? 1 : 0);
        out->audio = audio.get();
        out->sample_rate = audio->sampleRate;
        out->frames = buffer.getNumSamples();
        return new Lent (std::move (audio));
    }

    void* lendFont (void*, const char* path, CarveFxFont* out)
    {
        const juce::File file (juce::String::fromUTF8 (path));
        auto font = file.existsAsFile() ? plugins::soundfont::Font::load (file) : nullptr;
        if (font == nullptr)
            return nullptr;
        std::memcpy (out, &font->view, sizeof (CarveFxFont));
        return new Lent (std::move (font));
    }

    // A break slicer's loop, as readBreakFile read it for the slicer's
    // window (LiveSync's setBreakSource): two channels, shared.
    void* lendLoop (void*, const char* path, CarveLentAudio* out)
    {
        auto audio = plugins::readBreakFile (juce::File (juce::String::fromUTF8 (path)));
        if (audio == nullptr)
            return nullptr;
        const auto& buffer = audio->buffer;
        out->left = buffer.getReadPointer (0);
        out->right = buffer.getReadPointer (1);
        out->audio = audio.get();
        out->sample_rate = audio->sampleRate;
        out->frames = buffer.getNumSamples();
        return new Lent (std::move (audio));
    }

    // An SFZ player's instrument, as loadSfz read it for the player's
    // window (LiveSync's setSfzSource), laid out for the port.
    void* lendSfz (void*, const char* path, CarveFxSfz* out)
    {
        const juce::File file (juce::String::fromUTF8 (path));
        if (! file.existsAsFile())
            return nullptr;
        auto source = plugins::makeSfzSource (plugins::loadSfz (file), 0);
        std::memcpy (out, &source->view, sizeof (CarveFxSfz));
        return new Lent (std::move (source));
    }

    void release (void* handle)
    {
        delete static_cast<Lent*> (handle);
    }

    void unbind (void* handle)
    {
        std::unique_ptr<NativeBinding> binding (static_cast<NativeBinding*> (handle));
        if (binding == nullptr)
            return;
        if (binding->meters != nullptr)
        {
            const std::scoped_lock lock (binding->host->bindingsLock);
            std::erase (binding->host->bindings, binding.get());
        }
    }

    // What playback's native plugins reported since the last call, oldest
    // first, into their windows' Shareds (NativePlugin::publish), as their
    // kernels published it themselves after each block when this app ran
    // them. A reader that fell more than half the ring behind skips to the
    // newer half. Message thread.
    void publishNativeMeters (Host& host)
    {
        const std::scoped_lock lock (host.bindingsLock);
        std::array<float, CARVE_METER_VALUES> values {};
        for (auto* binding : host.bindings)
        {
            auto& ring = *binding->meters;
            const auto written = ring.written.load (std::memory_order_acquire);
            const auto from = std::max (binding->read, written - std::min<std::uint64_t> (written, CARVE_METER_RECORDS / 2));
            for (auto n = from; n < written; ++n)
            {
                const auto slot = (size_t) (n % CARVE_METER_RECORDS);
                const auto count = std::min<size_t> (ring.counts[slot].load (std::memory_order_relaxed), CARVE_METER_VALUES);
                for (size_t v = 0; v < count; ++v)
                    values[v] = ring.values[slot][v].load (std::memory_order_relaxed);
                binding->type->publish (binding->modelKey, std::span<const float> (values.data(), count));
            }
            binding->read = written;
        }
    }

    void destroy (void* instance)
    {
        auto* i = static_cast<Instance*> (instance);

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
    CoreSong toCoreSong (const model::Song& song, double sampleRate, const Listening& listening,
                         juce::StringArray& skipped, ClipCache* clipCache = nullptr)
    {
        ModelInstances instances (song);
        return coreSongOf (song, sampleRate, listening, instances, skipped, clipCache);
    }

    // The song as carve-core holds it (makeCarveSong), freed when it goes.
    using CarveSongPtr = std::unique_ptr<CarveSong, decltype (&carve_song_free)>;

    CarveSongPtr handOver (const CoreSong& song, juce::String& error)
    {
        return { makeCarveSong (song, error), &carve_song_free };
    }
}

// One engine's host: the Host its instruments are made by and the table
// carve-core is given for it (carve_engine_new, carve_analysis_new,
// carve_preview_new), whose context points at it. Each engine has its own,
// so playback's song and transport are not what an export, an analysis or a
// preview made meanwhile see. Outlives the engine: its instances point here.
struct CoreHost
{
    CoreHost() = default;
    CoreHost (const CoreHost&) = delete;
    CoreHost& operator= (const CoreHost&) = delete;

    Host host;
    const CarveInstrumentHost table { &host, create, prepare, render, destroy, latency, renderSidechain, locate, external,
                                      bind, unbind, setDelay, lendAudio, lendFont, release, lendLoop, lendSfz };
};

namespace
{
    // `host` set up for `song`, as the engine it belongs to plays it: its
    // create runs only while a song is loaded or prepared (carve_engine_load,
    // carve_analysis_new, carve_preview_new). An instance keeps the playback
    // flags it was made with.
    void pointHostAt (Host& host, const model::Song& song, double sampleRate, bool playback)
    {
        host.song = song;
        host.tempo = std::make_shared<const TempoSequence> (tempoSequenceOf (song));
        host.sampleRate = sampleRate;
        host.playback = playback;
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

    CoreHost host;   // outlives the engine
    pointHostAt (host.host, song, sampleRate, false);

    CarveEngineAudio* audio = nullptr;
    auto* engine = carve_engine_new (sampleRate, &host.table, &audio);
    if (engine == nullptr)
    {
        error = "carve-core would not start";
        return std::nullopt;
    }
    char err[512] {};
    // CARVE_DUMP_SONG=<file>: the song as carve-core is given it, to read
    // (written as a JSON song, carve-core/src/song.rs).
    if (auto* dump = std::getenv ("CARVE_DUMP_SONG"))
        juce::File (juce::String::fromUTF8 (dump)).replaceWithText (juce::JSON::toString (coreSongJson (coreSong)));
    const auto handed = handOver (coreSong, error);
    if (handed == nullptr || carve_engine_load_song (engine, handed.get(), err, sizeof (err)) != 0)
    {
        if (handed != nullptr)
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
    void keepOnly (CoreSong& coreSong, const std::set<juce::String>& included, bool masterPlugins)
    {
        auto in = [&] (const juce::String& id) { return included.count (id) > 0; };

        juce::StringArray groups, returns;
        std::vector<CoreBus> keptGroups, keptReturns;
        std::vector<CoreTrack> keptTracks;
        for (auto& group : coreSong.groups)
            if (in ("group:" + group.id))
            {
                groups.add (group.id);
                keptGroups.push_back (std::move (group));
            }
        for (auto& ret : coreSong.returns)
            if (in ("return:" + ret.id))
            {
                returns.add (ret.id);
                keptReturns.push_back (std::move (ret));
            }
        for (auto& track : coreSong.tracks)
        {
            const bool kept = track.group.isNotEmpty() ? groups.contains (track.group) : in (track.id);
            if (! kept)
                continue;
            std::erase_if (track.sends, [&returns] (const CoreSend& send) { return ! returns.contains (send.to); });
            keptTracks.push_back (std::move (track));
        }
        coreSong.tracks = std::move (keptTracks);
        coreSong.groups = std::move (keptGroups);
        coreSong.returns = std::move (keptReturns);
        if (! masterPlugins)
        {
            coreSong.masterEffects.clear();
            coreSong.masterVolumeDb = 0.0;
        }
    }

    // tracktion's tracksToDo by the names the song gives them: a
    // generator's id, "group:<id>" or "return:<id>".
    // Every track of `coreSong` by those names: an export of them all.
    std::set<juce::String> allTrackIdsOf (const CoreSong& coreSong)
    {
        std::set<juce::String> ids;
        for (const auto& group : coreSong.groups)
            ids.insert ("group:" + group.id);
        for (const auto& ret : coreSong.returns)
            ids.insert ("return:" + ret.id);
        for (const auto& track : coreSong.tracks)
            ids.insert (track.id);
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
    if (params.checkNodesForAudio && coreSong.tracks.empty())
    {
        error = TRANS ("Didn't find any audio to render");
        return nullptr;
    }

    const auto blockSize = (std::int64_t) juce::jmax (1, params.blockSize);
    const auto start = toSamples (params.time.getStart(), rate);
    std::unique_ptr<CoreExport> out (new CoreExport());
    pointHostAt (out->host->host, song, rate, false);
    out->skipped = skipped;
    out->engine = carve_engine_new (rate, &out->host->table, &out->audio);
    if (out->engine == nullptr)
    {
        error = "carve-core would not start";
        return nullptr;
    }
    char err[512] {};
    const auto handed = handOver (coreSong, error);
    if (handed == nullptr)
        return nullptr;
    if (carve_engine_load_song (out->engine, handed.get(), err, sizeof (err)) != 0)
    {
        error = err;
        return nullptr;
    }

    // The range, from its start -- before the song, silence. carve-core
    // plays from the range's start, or a lead-in before it (leadInSeconds)
    // when the range starts later in the song; that, and as much as its
    // output lags the song by, is rendered and not written.
    const auto latency = (std::int64_t) carve_engine_latency (out->engine);
    const auto playsFrom = std::max<std::int64_t> (0, start - toSamples (leadInSeconds, rate));
    out->total = toSamples (params.time.getLength() + (double) latency / rate, rate)
                 - latency;
    out->toWrite = out->total;
    out->silentLeft = std::max<std::int64_t> (0, -start);
    out->latencyLeft = std::max<std::int64_t> (0, start) - playsFrom + latency;
    out->blockSize = (int) blockSize;
    carve_engine_seek (out->engine, (double) playsFrom / rate);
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

CoreExport::CoreExport() : host (std::make_unique<CoreHost>()) {}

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
            const int len = blockSize;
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
CoreAnalysis::Request CoreAnalysis::request (const model::Song& song, double sampleRate, bool mastering)
{
    Request r;
    r.song = song;
    r.sampleRate = sampleRate;
    r.coreSong = std::make_shared<const CoreSong> (toCoreSong (song, sampleRate, { {}, mastering }, r.skipped));
    return r;
}

// The song's singers have just prepared their notes (toCoreSong), and a
// render started before they are synthesised has holes where they go.
bool CoreAnalysis::singersReady (const Request& r, int timeoutMs)
{
    return r.song == std::nullopt || waitForVoiceRenders (*r.song, timeoutMs);
}

std::unique_ptr<CoreAnalysis> CoreAnalysis::prepare (const Request& r, juce::String& error)
{
    if (r.song == std::nullopt || r.coreSong == nullptr)
        return nullptr;

    std::unique_ptr<CoreAnalysis> analysis (new CoreAnalysis());
    pointHostAt (analysis->host->host, *r.song, r.sampleRate, false);
    analysis->skipped = r.skipped;

    char err[512] {};
    const auto handed = handOver (*r.coreSong, error);
    if (handed == nullptr)
        return nullptr;
    analysis->handle = carve_analysis_new_song (handed.get(), &analysis->host->table, err, sizeof (err));
    if (analysis->handle == nullptr)
    {
        error = err;
        return nullptr;
    }
    return analysis;
}

std::unique_ptr<CoreAnalysis> CoreAnalysis::prepare (const model::Song& song, double sampleRate, juce::String& error,
                                                     bool mastering)
{
    const auto r = request (song, sampleRate, mastering);
    singersReady (r, 300000);
    return prepare (r, error);
}

CoreAnalysis::CoreAnalysis() : host (std::make_unique<CoreHost>()) {}

CoreAnalysis::~CoreAnalysis()
{
    carve_analysis_free (handle);
}

std::optional<juce::String> CoreAnalysis::run (juce::String& error, const std::atomic<std::int32_t>* cancel)
{
    static_assert (sizeof (std::atomic<std::int32_t>) == sizeof (std::int32_t)
                   && std::atomic<std::int32_t>::is_always_lock_free);
    char err[512] {};
    auto* json = carve_analysis_run (handle, cancel != nullptr ? reinterpret_cast<const std::int32_t*> (cancel) : nullptr,
                                     err, sizeof (err));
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
CorePreview::CorePreview() : host (std::make_unique<CoreHost>()) {}

CorePreview::Request CorePreview::request (const model::Song& song, const juce::String& effectId,
                                           const juce::String& overlayTrackId, const std::optional<Audition>& audition)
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
    auto coreSong = toCoreSong (copy, sampleRate, { audition, true }, skipped);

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
    const auto withoutExternal = [&externalEffects] (std::vector<CorePluginSpec>& effects)
    {
        std::erase_if (effects, [&externalEffects] (const CorePluginSpec& spec) { return externalEffects.count (spec.effect) > 0; });
    };
    for (auto& track : coreSong.tracks)
    {
        withoutExternal (track.effects);
        if (externalGenerators.count (track.id) > 0)
            track.instrument = CorePluginSpec { CARVE_PLUGIN_SILENCE };
    }
    for (auto* busses : { &coreSong.groups, &coreSong.returns })
        for (auto& bus : *busses)
            withoutExternal (bus.effects);
    withoutExternal (coreSong.masterEffects);

    Request r;
    r.coreSong = std::make_shared<const CoreSong> (std::move (coreSong));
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
    if (r.song == std::nullopt)
        return nullptr;

    // Its own host: the instruments carve_preview_new makes on this worker
    // are the preview's, whatever the message thread loads meanwhile.
    std::unique_ptr<CorePreview> preview (new CorePreview());
    pointHostAt (preview->host->host, *r.song, sampleRate, false);
    char err[512] {};
    const auto handed = r.coreSong != nullptr ? handOver (*r.coreSong, error) : CarveSongPtr (nullptr, &carve_song_free);
    if (handed == nullptr)
        return nullptr;
    preview->handle = carve_preview_new_song (handed.get(), r.effectId.toRawUTF8(), r.overlayTrackId.toRawUTF8(),
                                              &preview->host->table, err, sizeof (err));
    if (preview->handle == nullptr)
    {
        error = err;
        return nullptr;
    }
    return preview;
}

std::unique_ptr<CorePreview> CorePreview::prepare (const model::Song& song, const juce::String& effectId,
                                                   const juce::String& overlayTrackId,
                                                   const std::optional<Audition>& audition, juce::String& error)
{
    const auto r = request (song, effectId, overlayTrackId, audition);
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
    std::vector<float>* const kept[] { &signals.input, &signals.overlay, &signals.sidechain };
    for (int which = 0; which < (int) std::size (kept); ++which)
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
        kept[which]->assign (data, data + length);
    }
    return signals;
}

std::int64_t effectPreviewKey (const juce::ValueTree& songState, const juce::String& effectId,
                               const juce::String& overlayTrackId, const std::optional<Audition>& audition)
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
    juce::String listened = "song";
    if (audition)
    {
        listened = "audition";
        for (const auto& entry : audition->entries)
            listened << "\n" << entry.generatorId << " " << entry.patternId;
    }
    return (juce::String (copy.toXmlString()) + "\n" + overlayTrackId + "\n" + listened).hashCode64();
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
    : devices (d), host (std::make_unique<CoreHost>()), nativeMeters ([this] { publishNativeMeters (host->host); })
{
    nativeMeters.startTimerHz (30);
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
    nativeMeters.stopTimer();
    stopTimer();
    cancelPendingUpdate();
    close();
}

bool CorePlayback::open (double sampleRate, juce::String& error)
{
    rate = sampleRate;
    deviceRate = sampleRate;
    // The same host through every engine made again at a new rate: its
    // kept kernels and live instances carry on.
    engine = carve_engine_new (sampleRate, &host->table, &audio);
    if (engine == nullptr)
    {
        error = "carve-core would not start";
        return false;
    }
    click = std::make_unique<Click> (sampleRate);
    clickBeats.reset();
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
    wantedSong = songToPlay;
    wantedListening = listenTo;
    const bool taken = handSongOver (error);
    loadError = taken ? juce::String() : error.isNotEmpty() ? error : juce::String ("carve-core refused the song");

    // What plays on is an earlier version of this song, never the document
    // that was open before it.
    if (! taken && otherDocument)
        unload();
    otherDocument = false;

    if (onLoaded)
        onLoaded();
    return taken;
}

void CorePlayback::unload()
{
    const auto at = getPositionBeat();
    stop();
    loadedTempo.reset();
    sentLoop.reset();
    skipped.clear();
    if (engine == nullptr)
        return;

    CoreSong nothing;
    nothing.sampleRate = rate;
    juce::String error;
    if (const auto handed = handOver (nothing, error))
        carve_engine_load_song (engine, handed.get(), nullptr, 0);
    setPositionBeat (at);   // where the next song starts
}

bool CorePlayback::handSongOver (juce::String& error)
{
    const auto& songToPlay = *wantedSong;
    if (engine == nullptr)
    {
        error = "carve-core is not running";
        return false;
    }

    juce::StringArray left;
    auto started = juce::Time::getMillisecondCounterHiRes();
    auto lap = [&started]
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        return now - std::exchange (started, now);
    };
    LoadTimes times;
    const auto coreSong = toCoreSong (songToPlay, rate, wantedListening, left, &clipCache);
    host->host.hostedToReset.clear();   // of a load that failed
    pointHostAt (host->host, songToPlay, rate, true);
    times.convert = lap();
    const auto handed = handOver (coreSong, error);
    if (handed == nullptr)
        return false;
    times.handOver = lap();

    char err[512] {};
    if (carve_engine_load_song (engine, handed.get(), err, sizeof (err)) != 0)
    {
        error = err;
        return false;
    }
    carve_engine_load_times (engine, nullptr, &times.prepare, &times.replace);
    loadTimes = times;
    skipped = left;
    // After the song, so in its seconds. (The player has already moved the
    // loop it had to the new tempo, for the blocks in between.)
    const bool wasEmpty = loadedTempo == nullptr;
    loadedTempo = std::make_unique<TempoMap> (songToPlay);
    sendLoop();
    if (metronome || countInBars > 0)
        updateClick();
    if (wasEmpty && movedTo)
        setPositionBeat (*movedTo);
    host->host.resetHosted = false;
    if (! host->host.hostedToReset.empty())
    {
        // Off the device for the moment it takes: nothing may be processing
        // a plugin as it is reset. The song is where it was when it is back.
        if (! suspended)
            devices.removeAudioCallback (this);
        for (const auto& hosted : host->host.hostedToReset)
            hosted->clearSound();
        host->host.hostedToReset.clear();
        if (! suspended)
            devices.addAudioCallback (this);
    }
    return true;
}

void CorePlayback::startOver()
{
    letGoOfInstances();
    otherDocument = true;
}

void CorePlayback::letGoOfInstances()
{
    timerCallback();   // guide notes let go into the song they were played in
    // Kernels kept for a song loaded again are matched by model id: a copy
    // of this document has the same ids, and would play on with this one's
    // kernels, voices and all.
    host->host.kept.clear();
    clipCache.clear();
    if (engine != nullptr)
        carve_engine_start_over (engine);
}

void CorePlayback::resetSound()
{
    letGoOfInstances();
    host->host.resetHosted = true;
}

void CorePlayback::play()
{
    playing = true;
    host->host.playing = true;
    plugins::UtauSinger::setTransportPlaying (true);
    carve_engine_set_playing (engine, 1);
}

void CorePlayback::stop()
{
    playing = false;
    host->host.playing = false;
    plugins::UtauSinger::setTransportPlaying (false);
    carve_engine_set_playing (engine, 0);
    if (std::exchange (countInBars, 0) > 0)
        updateClick();
}

void CorePlayback::setPositionBeat (double beat)
{
    movedTo = std::max (0.0, beat);
    renderedBeforeMove = carve_engine_position (engine);

    // The song to come will send it.
    if (engine == nullptr || loadedTempo == nullptr)
        return;

    carve_engine_seek (engine, loadedTempo->secondsAt (*movedTo));
}

double CorePlayback::getPositionBeat()
{
    const auto seconds = getPosition();
    if (movedTo)
        return *movedTo;
    return loadedTempo != nullptr ? loadedTempo->beatAt (seconds) : 0.0;
}

double CorePlayback::getPosition()
{
    // Also frees what the device let go of (a replaced song's instruments).
    const auto rendered = carve_engine_position (engine);
    // Until the device has rendered since a position was set, the one set:
    // a bar stepped twice in a row steps from where the first put it.
    if (movedTo && juce::exactlyEqual (rendered, renderedBeforeMove))
        return loadedTempo != nullptr ? loadedTempo->secondsAt (*movedTo) : 0.0;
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

void CorePlayback::setLoop (bool shouldLoop, double startBeat, double endBeat)
{
    looping = shouldLoop;
    loopStartBeat = startBeat;
    loopEndBeat = endBeat;
    sendLoop();
}

void CorePlayback::sendLoop()
{
    // The song to come will send it.
    if (engine == nullptr || loadedTempo == nullptr)
        return;

    std::optional<std::pair<double, double>> wanted;
    if (looping)
        wanted.emplace (loadedTempo->secondsAt (loopStartBeat), loadedTempo->secondsAt (loopEndBeat));

    if (wanted == sentLoop)
        return;
    sentLoop = wanted;
    const auto [start, end] = wanted.value_or (std::pair (0.0, 0.0));
    carve_engine_set_loop (engine, wanted ? 1 : 0, start, end);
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

    // The song's place survives the new rate; its instruments are made again
    // for it.
    const auto at = getPositionBeat();
    const bool wasPlaying = playing;
    close();
    // A new engine: it has no song and no loop until this gives it both.
    loadedTempo.reset();
    sentLoop.reset();
    movedTo = at;
    juce::String error;
    const bool opened = open (newRate, error);
    renderedBeforeMove = carve_engine_position (engine);
    // Loaded even with no engine: that fails, and says so (onLoaded).
    const bool loaded = wantedSong && load (model::Song (*wantedSong), error, Listening (wantedListening));
    if (! opened)
        juce::Logger::writeToLog ("carve-core playback: " + error);

    // With nothing to play, the transport would run on in silence.
    if (wasPlaying && loaded)
        play();
    else if (wasPlaying)
        stop();
}

void CorePlayback::setMetronome (bool on)
{
    if (std::exchange (metronome, on) != on)
        updateClick();
}

void CorePlayback::playCountedIn (int bars)
{
    if (bars <= 0 || playing || engine == nullptr || loadedTempo == nullptr || ! wantedSong)
    {
        play();
        return;
    }

    countInBars = bars;
    updateClick();
    playing = true;
    host->host.playing = true;
    plugins::UtauSinger::setTransportPlaying (true);
    // Heard late by the song's effects, so let go that much early: the beat
    // after the last one counted is the song's first.
    const auto seconds = Click::countInSeconds (*wantedSong, *loadedTempo, getPositionBeat(), bars);
    carve_engine_play_after (engine, seconds - carve_engine_latency (engine) / rate);
}

void CorePlayback::updateClick()
{
    std::unique_ptr<Click::Beats> next;
    if ((metronome || countInBars > 0) && loadedTempo != nullptr && wantedSong)
        next = std::make_unique<Click::Beats> (Click::beatsOf (*wantedSong, *loadedTempo, getPositionBeat(), rate, metronome, countInBars));

    const juce::ScopedLock sl (devices.getAudioCallbackLock());
    clickBeats.swap (next);
    if (click != nullptr)
        click->setBeats (clickBeats.get());
}

void CorePlayback::setTap (PlaybackTap* newTap)
{
    // Held around every callback the manager makes.
    const juce::ScopedLock sl (devices.getAudioCallbackLock());
    tap = newTap;
}

void CorePlayback::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                                                     int numSamples, const juce::AudioIODeviceCallbackContext& context)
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

    if (click != nullptr)
        click->process (outputs[0], numOutputs > 1 ? right : nullptr, numSamples, carve_engine_audio_heard (audio), carve_engine_audio_counting (audio));

    if (tap != nullptr)
        tap->blockPlayed ({ carve_engine_audio_heard (audio), rate, numSamples,
                            context.hostTimeNs != nullptr ? (double) *context.hostTimeNs : -1.0, inputs, numInputs });
}

} // namespace carve::sync
