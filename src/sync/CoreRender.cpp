#include "CoreRender.h"

#include <algorithm>
#include <atomic>
#include <utility>
#include <map>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <set>

#include "base/RealtimeScope.h"
#include "carve_engine.h"
#include "EngineIds.h"
#include "CoreSong.h"
#include "EffectChains.h"
#include "EffectSync.h"
#include "RenderPreroll.h"

namespace carve::sync
{

//==============================================================================
namespace
{
    // One line per MIDI message an instrument is handed, with the absolute
    // sample, the same in both engines' logs so they can be diffed.
    void logMidi (const juce::String& who, std::int64_t blockStart, double rate, const te::MidiMessageArray& midi)
    {
        for (auto& m : midi)
        {
            auto bytes = juce::String::toHexString (m.getRawData(), juce::jmin (m.getRawDataSize(), 16));
            std::fprintf (stderr, "MIDI %s %lld %s\n", who.toRawUTF8(),
                          (long long) (blockStart + juce::roundToInt (m.getTimeStamp() * rate)), bytes.toRawUTF8());
        }
    }

    // Sits in front of an instrument in tracktion's graph and logs its MIDI.
    struct MidiLogger : public te::Plugin
    {
        explicit MidiLogger (te::PluginCreationInfo info) : te::Plugin (info) {}
        static const char* xmlTypeName;
        juce::String getName() const override                  { return "MIDI Logger"; }
        juce::String getPluginType() override                  { return xmlTypeName; }
        juce::String getSelectableDescription() override       { return getName(); }
        bool takesMidiInput() override                         { return true; }
        bool takesAudioInput() override                        { return true; }
        bool producesAudioWhenNoAudioInput() override          { return false; }
        void initialise (const te::PluginInitialisationInfo& info) override  { rate = info.sampleRate; }
        void deinitialise() override {}
        void applyToBuffer (const te::PluginRenderContext& fc) override
        {
            if (fc.bufferForMidiMessages != nullptr)
                logMidi (ownerTrack, std::llround (fc.editTime.getStart().inSeconds() * rate), rate, *fc.bufferForMidiMessages);
        }
        double rate = 48000.0;
        juce::String ownerTrack;
    };
    const char* MidiLogger::xmlTypeName = "carveMidiLogger";
}

void logInstrumentMidi (te::Edit& edit)
{
    static bool registered = false;
    if (! registered)
    {
        edit.engine.getPluginManager().createBuiltInType<MidiLogger>();
        registered = true;
    }
    for (auto* track : te::getAudioTracks (edit))
        if (auto plugin = edit.getPluginCache().createNewPlugin (MidiLogger::xmlTypeName, {}))
        {
            static_cast<MidiLogger*> (plugin.get())->ownerTrack = getGeneratorTrackId (*track);
            track->pluginList.insertPlugin (plugin, 0, nullptr);
        }
}

//==============================================================================
namespace
{
    //==============================================================================
    // carve-core's instrument host (carve_engine.h) over the plugins EditSync
    // made: the generator's instrument, found on its track, driven as
    // tracktion's PluginNode would drive it.
    struct Host
    {
        te::Edit* edit = nullptr;   // the edit whose plugins the next song plays
        double sampleRate = 48000.0;
        std::int64_t preroll = 0;   // samples of silence each instrument runs before the song
        // Playback (CorePlayback) rather than an export: the plugins are the
        // ones the user is playing and editing, so they are not reset,
        // primed, switched to non-realtime or deinitialised, and they are
        // told whether the transport runs rather than that they render.
        bool playback = false;
        std::atomic<bool> playing { false };
    };

    // The rate and block size playback last prepared each plugin for, by its
    // id: an export of the same Edit's plugins initialises them for its own,
    // and puts them back to these after. Message thread only.
    std::map<te::EditItemID, std::pair<double, int>>& theHostFormats()
    {
        static std::map<te::EditItemID, std::pair<double, int>> formats;
        return formats;
    }

    struct Instance
    {
        te::Plugin::Ptr plugin;
        double sampleRate = 48000.0;
        int maxBlock = 0;
        te::MidiMessageArray midi;
        std::int64_t position = 0;   // samples rendered: the edit time of the next block
        bool effect = false;         // processes the block in place, rather than writing it
        bool primed = false;         // run through what an export runs before the song (prime)
        std::vector<float> primeLeft, primeRight;   // prime's silence, made in prepare
        juce::AudioBuffer<float> flush;             // an external plugin's, likewise
        juce::AudioBuffer<float> sidechain;   // the channels a sidechained effect processes
        te::MidiMessageArray subMidi;         // a sub-block's share of `midi`
        int subBlock = 0;                     // samples per automation read; 0 the whole block
        std::optional<std::int64_t> shift;    // samples the plugin's edit time trails the song by
        juce::String logAs;          // CARVE_LOG_MIDI: the generator id its MIDI is logged under
        const Host* host = nullptr;  // the host it was made by, for whether the song plays
        // Made for playback, not an export or an analysis. Its own, not the
        // host's: the host is shared, and an analysis set up while the song
        // plays (Mix Check) turns the host's off under instances playing.
        bool playback = false;
        bool initialised = false;    // counted in the plugin's initialiseCount, undone by destroy
    };

    // A group's or a return's track, by carve-core's name for it:
    // "group:<id>" or "return:<id>".
    te::AudioTrack* findBusTrack (te::Edit& edit, const juce::String& busId)
    {
        for (auto* track : te::getAudioTracks (edit))
            if ((isGroupTrack (*track) && busId == "group:" + getGroupTrackId (*track))
                || (isReturnTrack (*track) && busId == "return:" + getReturnTrackId (*track)))
                return track;
        return nullptr;
    }

    te::Plugin* instrumentOf (te::AudioTrack& track)
    {
        for (auto* plugin : track.pluginList)
            if (plugin->isSynth())
                return plugin;
        return nullptr;
    }

    // The plugins EditSync made, found by the model's ids: what the song
    // carve-core plays (CoreSong.h) names, and all it reads of the Edit.
    class EditInstances : public CoreInstances
    {
    public:
        explicit EditInstances (te::Edit& e) : edit (e) {}

        te::Plugin* instrument (const juce::String& generatorId) override
        {
            auto* track = findGeneratorTrack (edit, generatorId);
            return track != nullptr ? instrumentOf (*track) : nullptr;
        }

        te::Plugin* effect (const juce::String& ownerId, const juce::String& effectId) override
        {
            if (ownerId.isEmpty())
                return detail::findEffectPlugin (edit.getMasterPluginList(), effectId);
            auto* track = ownerId.startsWith ("group:") || ownerId.startsWith ("return:") ? findBusTrack (edit, ownerId)
                                                                                          : findGeneratorTrack (edit, ownerId);
            return track != nullptr ? detail::findEffectPlugin (*track, effectId) : nullptr;
        }

    private:
        te::Edit& edit;
    };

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
        EditInstances instances (*host.edit);
        auto* instance = new Instance();
        instance->effect = effectId.isNotEmpty();
        instance->plugin = instance->effect ? instances.effect (busId.isNotEmpty() ? busId : generatorId, effectId)
                                            : instances.instrument (generatorId);
        if (! instance->effect && std::getenv ("CARVE_LOG_MIDI") != nullptr)
            instance->logAs = generatorId;
        instance->position = host.playback ? 0 : -host.preroll;
        instance->primed = host.playback;   // playback starts where it is, with nothing to throw away
        instance->host = &host;
        instance->playback = host.playback;
        return instance;
    }

    void process (Instance&, juce::AudioBuffer<float>&);

    void render (void* instance, const CarveHostEvent* events, size_t numEvents, float* left, float* right, uint32_t numSamples);

    // The audio half of prepare, run at the first block, on whichever thread
    // renders.
    void prime (Instance& i)
    {
        i.primed = true;
        // What tracktion's renderer does to a plugin from outside before an
        // export (Renderer::RenderTask's setAllPluginsRealtime and
        // flushAllPlugins), after prepare has told it it is not running in
        // real time: reset, and fed silence until it gives silence back.
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (i.plugin.get()); external != nullptr && external->isEnabled())
        {
            external->reset();
            if (i.flush.getNumSamples() > 0)
            {
                const auto blocks = (int) (20.0 / (i.maxBlock / i.sampleRate) + 1);
                for (int b = 0; b < blocks; ++b)
                {
                    i.flush.clear();
                    external->applyToBuffer (te::PluginRenderContext (&i.flush, juce::AudioChannelSet::canonicalChannelSet (i.flush.getNumChannels()),
                                                                      0, i.maxBlock, nullptr, 0.0, te::TimeRange(), false, false, true, true));
                    if (te::isAudioDataAlmostSilent (i.flush.getReadPointer (0), i.maxBlock))
                        break;
                }
            }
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
        if (i.plugin == nullptr)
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
            i.midi.addMidiMessage (juce::MidiMessage (events[e].data, (int) events[e].size, (double) events[e].offset / i.sampleRate),
                                   te::MPESourceID {});
        if (i.logAs.isNotEmpty())
            logMidi (i.logAs, i.position, i.sampleRate, i.midi);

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
        if (i.plugin != nullptr && ! i.primed)
            prime (i);
        i.position = sample;
    }

    // The latency of the plugins up to and including this one on its track:
    // PluginNode reads a plugin's automation that much earlier
    // (automationAdjustmentTime), so it moves with the sound it acts on.
    std::int64_t latencyOf (te::Plugin& plugin, double sampleRate)
    {
        return plugin.isEnabled() ? juce::jmax (0, juce::roundToInt (plugin.getLatencySeconds() * sampleRate)) : 0;
    }

    // The plugins in `list` up to and including `plugin` (all of them when
    // it is not there), and whether it was.
    std::pair<std::int64_t, bool> latencyUpTo (te::PluginList& list, te::Plugin* plugin, double sampleRate)
    {
        std::int64_t total = 0;
        for (auto* p : list)
        {
            total += latencyOf (*p, sampleRate);
            if (p == plugin)
                return { total, true };
        }
        return { total, false };
    }

    std::int64_t outputLatency (te::AudioTrack&, double sampleRate);

    // What reaches a track's plugins from other tracks, lined up with the
    // slowest of them: the tracks routed into it (a group's members) and,
    // for a return, the sends into its bus.
    std::int64_t inputLatency (te::AudioTrack& track, double sampleRate)
    {
        auto* auxReturn = track.pluginList.findFirstPluginOfType<te::AuxReturnPlugin>();
        std::int64_t slowest = 0;
        for (auto* other : te::getAudioTracks (track.edit))
        {
            if (other == &track)
                continue;
            if (other->getOutput().getDestinationTrack() == &track)
                slowest = std::max (slowest, outputLatency (*other, sampleRate));
            if (auxReturn != nullptr)
                for (auto* p : other->pluginList)
                    if (auto* send = dynamic_cast<te::AuxSendPlugin*> (p); send != nullptr && send->isEnabled()
                                                                           && send->busNumber.get() == auxReturn->busNumber.get())
                        slowest = std::max (slowest, latencyUpTo (other->pluginList, send, sampleRate).first);
        }
        return slowest;
    }

    std::int64_t outputLatency (te::AudioTrack& track, double sampleRate)
    {
        return inputLatency (track, sampleRate) + latencyUpTo (track.pluginList, nullptr, sampleRate).first;
    }

    std::int64_t latencyBefore (te::Plugin& plugin, double sampleRate)
    {
        auto& edit = plugin.edit;
        if (auto* track = dynamic_cast<te::AudioTrack*> (plugin.getOwnerTrack()))
            return inputLatency (*track, sampleRate) + latencyUpTo (track->pluginList, &plugin, sampleRate).first;

        // A master plugin: its input is the tracks that reach the master,
        // lined up with the slowest.
        std::int64_t slowest = 0;
        for (auto* track : te::getAudioTracks (edit))
            if (track->getOutput().getDestinationTrack() == nullptr)
                slowest = std::max (slowest, outputLatency (*track, sampleRate));
        return slowest + latencyUpTo (edit.getMasterPluginList(), &plugin, sampleRate).first;
    }

    void process (Instance& i, juce::AudioBuffer<float>& buffer)
    {
        if (! i.shift)
            i.shift = latencyBefore (*i.plugin, i.sampleRate);

        const int n = buffer.getNumSamples();
        const auto blockStart = te::TimePosition::fromSamples (i.position, i.sampleRate);
        const auto blockLength = te::TimePosition::fromSamples (i.position + n, i.sampleRate) - blockStart;
        const auto adjust = te::TimeDuration::fromSamples (-*i.shift, i.sampleRate);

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
            const auto subStart = te::toPosition (blockLength) * propStart;
            const auto subEnd = te::toPosition (blockLength) * propEnd;

            auto* midi = &i.midi;
            if (len < n)
            {
                i.subMidi.clear();
                for (; midiIndex < i.midi.size(); ++midiIndex)
                {
                    const auto& m = i.midi[midiIndex];
                    if (m.getTimeStamp() >= subEnd.inSeconds())
                        break;
                    i.subMidi.addMidiMessage (m, m.getTimeStamp() - subStart.inSeconds(), m.mpeSourceID);
                }
                midi = &i.subMidi;
            }

            juce::AudioBuffer<float> part (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), done, len);
            const te::TimeRange time (blockStart + te::toDuration (subStart) + adjust, blockStart + te::toDuration (subEnd) + adjust);
            const bool playback = i.playback;
            te::PluginRenderContext context (&part, juce::AudioChannelSet::canonicalChannelSet (part.getNumChannels()), 0, len,
                                             midi, 0.0, time, playback ? i.host->playing.load (std::memory_order_relaxed) : true,
                                             false, ! playback, false);
            i.plugin->applyToBufferWithAutomation (context);
            done += len;
        }
        i.position += n;
    }

    // The channels a sidechained plugin gets, as tracktion's graph lays them
    // out (EditNodeBuilder createSidechainInputNodeForPlugin, PluginNode):
    // each wire adds a source channel -- the track's own first, then the
    // sidechain source's -- into a plugin channel. None at all: the track
    // as it is.
    int sidechainChannels (te::Plugin& plugin)
    {
        int inputs = 2;
        for (int w = 0; w < plugin.getNumWires(); ++w)
            if (auto* wire = plugin.getWire (w))
                inputs = juce::jmax (inputs, wire->destChannelIndex + 1);
        return juce::jmax (inputs, plugin.getNumOutputChannelsGivenInputs (inputs));
    }

    void renderSidechain (void* instance, float* left, float* right, const float* sideLeft, const float* sideRight, uint32_t numSamples)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (i.plugin == nullptr)
            return;
        if (! i.primed)
            prime (i);
        const int n = (int) numSamples;
        i.midi.clear();

        auto& plugin = *i.plugin;
        const int channelCount = i.sidechain.getNumChannels();
        if (plugin.getNumWires() == 0 || channelCount <= 0)
        {
            float* channels[] = { left, right };
            juce::AudioBuffer<float> buffer (channels, 2, n);
            return process (i, buffer);
        }

        juce::AudioBuffer<float> buffer (i.sidechain.getArrayOfWritePointers(), channelCount, n);
        buffer.clear();
        const float* sources[] = { left, right, sideLeft, sideRight };
        for (int w = 0; w < plugin.getNumWires(); ++w)
            if (auto* wire = plugin.getWire (w))
            {
                const int from = wire->sourceChannelIndex, to = wire->destChannelIndex;
                if (juce::isPositiveAndBelow (from, 4) && juce::isPositiveAndBelow (to, buffer.getNumChannels()))
                    buffer.addFrom (to, 0, sources[from], n);
            }

        process (i, buffer);
        juce::FloatVectorOperations::copy (left, buffer.getReadPointer (0), n);
        juce::FloatVectorOperations::copy (right, buffer.getReadPointer (1), n);
    }

    void prepare (void* instance, double sampleRate, uint32_t maxBlock)
    {
        auto& i = *static_cast<Instance*> (instance);
        i.sampleRate = sampleRate;
        i.maxBlock = (int) maxBlock;
        if (i.plugin == nullptr)
            return;
        i.midi.reserve (1024);
        if (i.effect && i.plugin->getSidechainSourceID().isValid())
            i.sidechain.setSize (sidechainChannels (*i.plugin), (int) maxBlock);
        const te::PluginInitialisationInfo format { te::TimePosition::fromSamples (i.position, sampleRate), sampleRate, (int) maxBlock };
        if (i.playback)
        {
            // Playback's instances share the plugin's one initialisation,
            // which they never undo: a track re-made while playing carries on.
            if (i.plugin->baseClassNeedsInitialising())
                i.plugin->baseClassInitialise (format);
            theHostFormats()[i.plugin->itemID] = { sampleRate, (int) maxBlock };
            // What follows starts a plugin over for an export. In playback it
            // is the plugin the user hears and edits: a track re-made while
            // playing (another instance over the same plugin) carries on.
            if (i.plugin->isAutomationNeeded())
                i.subBlock = std::max (128, 128 * juce::roundToInt (sampleRate / 44100.0));
            i.subMidi.reserve (1024);
            return;
        }
        // Counted, so destroy's deinitialise leaves a plugin playback holds
        // initialised; at this rate and block size even then (tracktion
        // initialises again when they change), as tracktion's renderer does.
        // Held by playback (the main Edit's, exported while carve-core plays
        // it), it is started over as a new instance besides: initialising
        // again would leave it as it was, and reset alone does not start
        // every plugin over (--check-reinitialise, "reset while held").
        const bool held = ! i.plugin->baseClassNeedsInitialising();
        i.plugin->baseClassInitialise (format);
        i.initialised = true;
        if (held)
        {
            i.plugin->deinitialise();
            i.plugin->initialise (format);
        }
        // Initialising again leaves a plugin as it was (playback keeps a
        // voice going through a graph rebuild); reset is what starts it over
        // as a new one, so a kept Edit renders a song as a fresh one would
        // (tests/ReinitialiseCheck.cpp). An external plugin's is in prime.
        if (dynamic_cast<te::ExternalPlugin*> (i.plugin.get()) == nullptr)
            i.plugin->reset();
        // shouldUseFineGrainAutomation: automation (curves or modifiers)
        // makes tracktion read a plugin's parameters every 128 samples.
        if (i.plugin->isAutomationNeeded())
        {
            i.subBlock = std::max (128, 128 * juce::roundToInt (sampleRate / 44100.0));
            i.subMidi.reserve (1024);
        }

        // The rest is audio, and waits for the first block (prime): this
        // runs on the message thread, which a mix analysis must not hold up
        // for what can take a few hundred milliseconds of rendering. Its
        // buffers are made here, as the render must not allocate.
        i.primeLeft.assign ((size_t) maxBlock, 0.0f);
        i.primeRight.assign ((size_t) maxBlock, 0.0f);
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (i.plugin.get()); external != nullptr && external->isEnabled())
        {
            if (auto* pluginInstance = external->getAudioPluginInstance())
                pluginInstance->setNonRealtime (true);
            if (maxBlock > 0 && (external->getNumInputs() > 0 || external->getNumOutputs() > 0))
                i.flush.setSize (juce::jmax (1, external->getNumInputs(), external->getNumOutputs()), (int) maxBlock);
        }
    }

    // In samples, as tracktion's PluginNode rounds it.
    uint32_t latency (void* instance)
    {
        auto& i = *static_cast<Instance*> (instance);
        if (i.plugin == nullptr)
            return 0;
        return (uint32_t) juce::jmax (0, juce::roundToInt (i.plugin->getLatencySeconds() * i.sampleRate));
    }

    void destroy (void* instance)
    {
        auto* i = static_cast<Instance*> (instance);
        // Playback leaves the plugin as it found it: the Edit still has it,
        // and a newer instance (the song loaded again) may be playing it.
        if (i->playback || i->plugin == nullptr)
        {
            delete i;
            return;
        }
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (i->plugin.get()))
            if (auto* pluginInstance = external->getAudioPluginInstance())
                pluginInstance->setNonRealtime (false);
        if (i->initialised)
            i->plugin->baseClassDeinitialise();
        // Still held by playback (the main Edit's, exported meanwhile): back
        // to playback's rate and block size, and started over as a new
        // instance, so what the export left in it (voices, a reverb's tail)
        // is not heard when playback goes on.
        if (! i->plugin->baseClassNeedsInitialising())
            if (const auto f = theHostFormats().find (i->plugin->itemID); f != theHostFormats().end())
            {
                const te::PluginInitialisationInfo format { te::TimePosition(), f->second.first, f->second.second };
                i->plugin->baseClassInitialise (format);   // the rate and block size it keeps
                i->plugin->baseClassDeinitialise();
                i->plugin->deinitialise();
                i->plugin->initialise (format);
                i->plugin->reset();
            }
        delete i;
    }
}

//==============================================================================
namespace
{
    // The block size of an export (and of renderWithCore).
    constexpr std::int64_t exportBlock = 512;

    // The song carve-core plays, from the model; the Edit only for its
    // plugins (EditInstances).
    juce::var toCoreSong (te::Edit& edit, const model::Song& song, double sampleRate, const Listening& listening,
                          juce::StringArray& skipped)
    {
        EditInstances instances (edit);
        return coreSongOf (song, sampleRate, listening, instances, edit.engine, skipped);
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
    bool useHostFor (te::Edit& edit, double sampleRate, juce::String& error, bool playback = false,
                     std::optional<std::int64_t> preroll = {})
    {
        auto& host = theHost();
        static CarveInstrumentHost table {};
        static bool installed = false;

        host.edit = &edit;
        host.sampleRate = sampleRate;
        host.playback = playback;
        // An export's preroll (RenderPreroll.h), plus the blocks tracktion's
        // renderer runs before even that (NodeRenderContext's
        // numPreRenderBlocks): everything an instrument hears before the song.
        const auto preRenderBlocks = (std::int64_t) (sampleRate / 2 / exportBlock + 1);
        host.preroll = preroll.value_or (getPrerollSamples ((int) exportBlock, sampleRate) + preRenderBlocks * exportBlock);

        if (installed)
            return true;

        table = { &host, create, prepare, render, destroy, latency, renderSidechain, locate };
        char err[512] {};
        if (carve_set_instrument_host (&table, err, sizeof (err)) != 0)
        {
            error = err;
            return false;
        }
        installed = true;
        return true;
    }
}

std::optional<CoreRender> renderWithCore (te::Edit& edit, const model::Song& song, double sampleRate,
                                          double lengthSeconds, juce::String& error)
{
    CoreRender result;
    const auto coreSong = toCoreSong (edit, song, sampleRate, { {}, isMasteringActive (edit) }, result.skipped);

    if (! useHostFor (edit, sampleRate, error))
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
    std::set<juce::String> idsOf (const juce::Array<te::Track*>& tracks)
    {
        std::set<juce::String> ids;
        for (auto* track : tracks)
            if (auto* audioTrack = dynamic_cast<te::AudioTrack*> (track))
                ids.insert (isGroupTrack (*audioTrack)    ? "group:" + getGroupTrackId (*audioTrack)
                            : isReturnTrack (*audioTrack) ? "return:" + getReturnTrackId (*audioTrack)
                                                          : getGeneratorTrackId (*audioTrack));
        return ids;
    }
}

std::unique_ptr<CoreExport> CoreExport::prepare (const te::Renderer::Parameters& params, const model::Song& song,
                                                 juce::String& error)
{
    auto& edit = *params.edit;
    const auto rate = params.sampleRateForAudio;
    juce::StringArray skipped;
    auto coreSong = toCoreSong (edit, song, rate, { {}, isMasteringActive (edit) }, skipped);
    if (! skipped.isEmpty())
    {
        error = "carve-core does not carry " + skipped.joinIntoString ("; ");
        return nullptr;
    }

    const auto included = te::toTrackArray (edit, params.tracksToDo);
    keepOnly (coreSong, idsOf (included), params.useMasterPlugins);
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
    const auto blockSize = (std::int64_t) juce::jmax (1, params.blockSizeForAudio);
    const auto preRenderBlocks = (std::int64_t) (rate / 2 / (double) blockSize + 1);
    const auto start = te::toSamples (params.time.getStart(), rate);
    const auto playsFrom = start - preRenderBlocks / 2 * blockSize;
    const auto stoppedFor = (preRenderBlocks - preRenderBlocks / 2) * blockSize;
    if (! useHostFor (edit, rate, error, false, stoppedFor + std::max<std::int64_t> (0, -playsFrom)))
        return nullptr;

    std::unique_ptr<CoreExport> out (new CoreExport());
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
    out->total = te::toSamples (params.time.getLength() + te::TimeDuration::fromSamples (latency, rate), rate) - latency;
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
    te::AudioFileUtils::addBWAVStartToMetadata (metadata, start);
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
std::unique_ptr<CoreAnalysis> CoreAnalysis::prepare (te::Edit& edit, const model::Song& song, double sampleRate,
                                                     juce::String& error)
{
    std::unique_ptr<CoreAnalysis> analysis (new CoreAnalysis());
    const auto coreSong = toCoreSong (edit, song, sampleRate, { {}, isMasteringActive (edit) }, analysis->skipped);

    if (! useHostFor (edit, sampleRate, error))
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
CorePlayback::CorePlayback (te::Edit& e, juce::AudioDeviceManager& d)
    : edit (e), devices (d)
{
}

std::unique_ptr<CorePlayback> CorePlayback::start (te::Edit& edit, juce::AudioDeviceManager& devices, juce::String& error)
{
    auto* device = devices.getCurrentAudioDevice();
    if (device == nullptr)
    {
        error = "no audio device";
        return nullptr;
    }

    std::unique_ptr<CorePlayback> playback (new CorePlayback (edit, devices));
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
    const auto coreSong = toCoreSong (edit, songToPlay, rate, listening, left);
    if (! useHostFor (edit, rate, error, true))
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
    carve_engine_set_playing (engine, 1);
}

void CorePlayback::stop()
{
    playing = false;
    theHost().playing = false;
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
