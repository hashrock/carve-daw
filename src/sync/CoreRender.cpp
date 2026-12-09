#include "CoreRender.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "carve_engine.h"
#include "EngineIds.h"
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


namespace
{
    juce::var object (std::initializer_list<std::pair<const char*, juce::var>> properties)
    {
        auto* o = new juce::DynamicObject();
        for (const auto& [name, value] : properties)
            o->setProperty (name, value);
        return juce::var (o);
    }

    // Why a generator's sound would not be the one tracktion makes, or empty.
    juce::String notCarried (const model::Generator& generator)
    {
        if (! generator.getSends().empty())
            return "sends";
        if (! generator.getAutomationLanes().empty())
            return "automation";
        if (generator.getGroupId().isNotEmpty())
            return "a group";
        return {};
    }

    //==============================================================================
    // carve-core's instrument host (carve_engine.h) over the plugins EditSync
    // made: the generator's instrument, found on its track, driven as
    // tracktion's PluginNode would drive it.
    struct Host
    {
        te::Edit& edit;
        double sampleRate = 48000.0;
        std::int64_t preroll = 0;   // samples of silence each instrument runs before the song
    };

    struct Instance
    {
        te::Plugin::Ptr plugin;
        double sampleRate = 48000.0;
        int maxBlock = 0;
        te::MidiMessageArray midi;
        std::int64_t position = 0;   // samples rendered: the edit time of the next block
        bool effect = false;         // processes the block in place, rather than writing it
        juce::String logAs;          // CARVE_LOG_MIDI: the generator id its MIDI is logged under
    };

    te::Plugin* instrumentOf (te::AudioTrack& track)
    {
        for (auto* plugin : track.pluginList)
            if (plugin->isSynth())
                return plugin;
        return nullptr;
    }

    void* create (void* context, const char* specJson, char* err, size_t errLen)
    {
        auto& host = *static_cast<Host*> (context);
        const auto spec = juce::JSON::parse (juce::String::fromUTF8 (specJson));
        const juce::String generatorId = spec["generator"];
        const juce::String effectId = spec["effect"];
        auto* track = findGeneratorTrack (host.edit, generatorId);

        // { "effect": id, "generator": its track's generator, or none for the master's }
        te::Plugin* plugin = nullptr;
        if (effectId.isNotEmpty())
            plugin = generatorId.isEmpty() ? detail::findEffectPlugin (host.edit.getMasterPluginList(), effectId)
                                           : track != nullptr ? detail::findEffectPlugin (*track, effectId) : nullptr;
        else if (track != nullptr)
            plugin = instrumentOf (*track);

        if (plugin == nullptr)
        {
            (effectId.isNotEmpty() ? "no effect " + effectId : "no instrument for generator " + generatorId).copyToUTF8 (err, errLen);
            return nullptr;
        }

        auto* instance = new Instance();
        instance->plugin = plugin;
        instance->effect = effectId.isNotEmpty();
        if (! instance->effect && std::getenv ("CARVE_LOG_MIDI") != nullptr)
            instance->logAs = generatorId;
        instance->position = -host.preroll;
        return instance;
    }

    void render (void* instance, const CarveHostEvent* events, size_t numEvents, float* left, float* right, uint32_t numSamples)
    {
        auto& i = *static_cast<Instance*> (instance);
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

        const auto start = te::TimePosition::fromSamples (i.position, i.sampleRate);
        const auto end = te::TimePosition::fromSamples (i.position + n, i.sampleRate);
        te::PluginRenderContext context (&buffer, juce::AudioChannelSet::stereo(), 0, n, &i.midi, 0.0,
                                         te::TimeRange (start, end), true, false, true, false);
        i.plugin->applyToBufferWithAutomation (context);
        i.position += n;
    }

    void prepare (void* instance, double sampleRate, uint32_t maxBlock)
    {
        auto& i = *static_cast<Instance*> (instance);
        i.sampleRate = sampleRate;
        i.maxBlock = (int) maxBlock;
        i.midi.reserve (1024);
        if (i.plugin->baseClassNeedsInitialising())
            i.plugin->baseClassInitialise ({ te::TimePosition::fromSamples (i.position, sampleRate), sampleRate, (int) maxBlock });

        // An export starts early and throws the start away, so an instrument
        // has run that much silence before the song: a resampler's phase, say,
        // depends on it. Run the same here.
        std::vector<float> l ((size_t) maxBlock), r ((size_t) maxBlock);
        while (i.position < 0)
        {
            std::fill (l.begin(), l.end(), 0.0f);
            std::fill (r.begin(), r.end(), 0.0f);
            render (instance, nullptr, 0, l.data(), r.data(), (uint32_t) std::min<std::int64_t> (maxBlock, -i.position));
        }
    }

    // In samples, as tracktion's PluginNode rounds it.
    uint32_t latency (void* instance)
    {
        auto& i = *static_cast<Instance*> (instance);
        return (uint32_t) juce::jmax (0, juce::roundToInt (i.plugin->getLatencySeconds() * i.sampleRate));
    }

    void destroy (void* instance)
    {
        auto* i = static_cast<Instance*> (instance);
        if (! i->plugin->baseClassNeedsInitialising())
            i->plugin->baseClassDeinitialise();
        delete i;
    }
}

//==============================================================================
namespace
{
    // The block size of an export (and of renderWithCore).
    constexpr std::int64_t exportBlock = 512;

    // A generator's clips as EditSync compiled them into tracktion's MIDI
    // clips -- notes, controllers and SysEx triggers alike -- so that every
    // instrument gets what it would get from tracktion, without this
    // repeating how each one's content is made (ClipContent.h).
    juce::Array<juce::var> clipsOf (te::AudioTrack& track, double sampleRate, juce::StringArray& skipped, const juce::String& name)
    {
        juce::Array<juce::var> clips;

        // In the order tracktion merges them, which decides what plays first
        // when two clips have events on the same sample: by start, and of
        // clips starting together the one added last first (CombiningNode::
        // addInput puts a clip ahead of those that start where it does).
        const auto& trackClips = track.getClips();
        std::vector<int> ordered;
        for (int c = trackClips.size(); --c >= 0;)
            ordered.push_back (c);
        std::stable_sort (ordered.begin(), ordered.end(), [&] (int a, int b)
                          { return trackClips[a]->getStartBeat() < trackClips[b]->getStartBeat(); });

        for (auto index : ordered)
        {
            auto* clip = trackClips[index];
            auto* midiClip = dynamic_cast<te::MidiClip*> (clip);
            if (midiClip == nullptr)
            {
                skipped.addIfNotAlreadyThere (name + ": a clip that is not MIDI");
                continue;
            }
            if (midiClip->isLooping())
            {
                skipped.addIfNotAlreadyThere (name + ": a looping clip");
                continue;
            }

            const auto start = midiClip->getStartBeat().inBeats();
            const auto end = midiClip->getEndBeat().inBeats();
            const auto offset = midiClip->getOffsetInBeats().inBeats();

            auto& tempo = midiClip->edit.tempoSequence;
            const auto endSample = (std::int64_t) std::llround (tempo.toTime (midiClip->getEndBeat()).inSeconds() * sampleRate);
            const auto lastSample = tempo.toBeats (te::TimePosition::fromSamples (endSample - 1, sampleRate)).inBeats();
            // One sample before the clip end, in beats, as tracktion measures it.
            const auto oneSample = end - tempo.toBeats (tempo.toTime (midiClip->getEndBeat()) - te::TimeDuration::fromSeconds (1.0 / sampleRate)).inBeats();

            // Beats of the clip's own list, as tracktion's playback reads it.
            auto sequence = midiClip->getSequence().exportToPlaybackMidiSequence (*midiClip, te::MidiList::TimeBase::beatsRaw, false);
            // Only what plays inside the clip: tracktion's playback releases
            // whatever is still held at its end.
            std::vector<std::pair<double, const juce::MidiMessage*>> events;
            for (int i = 0; i < sequence.getNumEvents(); ++i)
            {
                const auto& message = sequence.getEventPointer (i)->message;
                const auto beat = message.getTimeStamp() - offset;   // from the clip start
                if (! message.isMetaEvent() && beat >= 0.0 && start + beat < end)
                    events.emplace_back (beat, &message);
            }

            // Everything goes across as MIDI bytes, in the sequence's order:
            // pairing note-ons with releases into notes would lose that
            // order, which instruments can hear -- 4OSC hands out its random
            // start phases note by note, and tracktion leaves out the
            // release of a note overlapped by another on its key.
            juce::Array<juce::var> midi;
            auto raw = [&] (double beat, const juce::MidiMessage& message)
            {
                juce::Array<juce::var> bytes;
                for (int b = 0; b < message.getRawDataSize(); ++b)
                    bytes.add ((int) message.getRawData()[b]);
                midi.add (object ({ { "beat", beat }, { "data", bytes } }));
            };

            // What is held when the clip ends, as tracktion's ActiveNoteList
            // has it: one release ends a key however often it was struck.
            std::array<std::array<bool, 128>, 17> held {};
            for (const auto& [beat, message] : events)
            {
                // A release within a sample of the clip end is played one
                // sample earlier, so the end does not drop it
                // (LoopingMidiNode::processSection).
                const auto nudged = message->isNoteOff() && std::abs (start + beat - end) <= oneSample;
                raw (nudged ? beat - oneSample : beat, *message);
                if (message->isNoteOn())
                    held[(size_t) message->getChannel()][(size_t) message->getNoteNumber()] = true;
                else if (message->isNoteOff())
                    held[(size_t) message->getChannel()][(size_t) message->getNoteNumber()] = false;
            }

            // tracktion's playback ends a clip one sample before its end
            // (LoopingMidiNode, isLastBlockOfClip; MidiNodeHelpers::
            // createNoteOffs): a release for each held key, by key, then the
            // sostenuto and sustain pedals up on every channel that had one.
            std::array<bool, 17> channelHeld {};
            for (int key = 0; key < 128; ++key)
                for (int channel = 1; channel <= 16; ++channel)
                    if (held[(size_t) channel][(size_t) key])
                    {
                        raw (lastSample - start, juce::MidiMessage::noteOff (channel, key));
                        channelHeld[(size_t) channel] = true;
                    }
            for (int channel = 1; channel <= 16; ++channel)
                if (channelHeld[(size_t) channel])
                {
                    raw (lastSample - start, juce::MidiMessage::controllerEvent (channel, 66, 0));
                    raw (lastSample - start, juce::MidiMessage::controllerEvent (channel, 64, 0));
                }

            clips.add (object ({ { "start", start }, { "length", end - start }, { "notes", juce::Array<juce::var>() }, { "midi", midi } }));
        }

        return clips;
    }
}

namespace
{
    // The effects EditSync put in `plugins`, in their order, as carve-core
    // specs; bypassed ones left out, as tracktion leaves them out. Why the
    // chain cannot be carried yet, if it cannot.
    juce::Array<juce::var> effectsOf (te::PluginList& plugins, const juce::String& generatorId, juce::String& why)
    {
        juce::Array<juce::var> effects;
        for (auto* plugin : plugins)
        {
            const auto effectId = getEffectId (*plugin);
            if (effectId.isEmpty() || ! plugin->isEnabled())
                continue;
            if (plugin->getSidechainSourceID().isValid())
                why = "a sidechain";
            effects.add (object ({ { "type", "hosted" }, { "generator", generatorId }, { "effect", effectId } }));
        }
        return effects;
    }
}

juce::var toCoreSong (te::Edit& edit, const model::Song& song, double sampleRate, juce::StringArray& skipped)
{
    const auto generators = song.getGenerators();
    bool anySolo = false;
    for (const auto& g : generators)
        anySolo = anySolo || g.isSoloed();

    juce::Array<juce::var> tracks;
    for (const auto& generator : generators)
    {
        auto* track = findGeneratorTrack (edit, generator.getId());
        if (track == nullptr)
            continue;

        // A sound this does not carry yet leaves the track out, said so,
        // rather than played wrong.
        auto mute = generator.isMuted() || (anySolo && ! generator.isSoloed());
        auto why = notCarried (generator);
        const auto effects = effectsOf (track->pluginList, generator.getId(), why);
        if (instrumentOf (*track) == nullptr)
            why = "no instrument (audio clips)";
        if (why.isNotEmpty() && ! mute)
        {
            skipped.add (generator.getName() + ": " + why);
            mute = true;
        }

        tracks.add (object ({
            { "id", generator.getId() },
            { "name", generator.getName() },
            { "instrument", object ({ { "type", "hosted" }, { "generator", generator.getId() } }) },
            { "volumeDb", generator.getVolumeDb() },
            { "pan", generator.getPan() },
            { "mute", mute },
            { "clips", clipsOf (*track, sampleRate, skipped, generator.getName()) },
            { "effects", effects },
        }));
    }

    juce::String masterWhy;
    auto masterEffects = effectsOf (edit.getMasterPluginList(), {}, masterWhy);
    if (masterWhy.isNotEmpty())
    {
        skipped.add ("master effects: " + masterWhy);
        masterEffects.clear();
    }

    juce::Array<juce::var> tempoChanges;
    for (const auto& change : song.getTempoChanges())
        tempoChanges.add (object ({ { "beat", change.getStartBeat() }, { "bpm", change.getBpm() } }));

    return object ({
        { "bpm", song.getTempo() },
        { "sampleRate", sampleRate },
        { "tail", 1.0 },
        { "masterVolumeDb", song.getMasterBus().getVolumeDb() },
        { "panLaw", song.getPanLaw() == model::Song::PanLaw::equalPower ? "equalPower" : "linear" },
        { "tempoChanges", tempoChanges },
        { "tracks", tracks },
        { "masterEffects", masterEffects },
    });
}

std::optional<CoreRender> renderWithCore (te::Edit& edit, const model::Song& song, double sampleRate,
                                          double lengthSeconds, juce::String& error)
{
    CoreRender result;
    const auto coreSong = toCoreSong (edit, song, sampleRate, result.skipped);

    // One host for the process, as carve-core allows: it reaches this edit.
    static Host* host = nullptr;
    static CarveInstrumentHost table {};
    if (host == nullptr)
    {
        // An export's preroll (RenderPreroll.h), plus the blocks tracktion's
        // renderer runs before even that (NodeRenderContext's
        // numPreRenderBlocks): everything an instrument hears before the song.
        const auto preRenderBlocks = (std::int64_t) (sampleRate / 2 / exportBlock + 1);
        host = new Host { edit, sampleRate, getPrerollSamples ((int) exportBlock, sampleRate) + preRenderBlocks * exportBlock };
        table = { host, create, prepare, render, destroy, latency };
        char err[512] {};
        if (carve_set_instrument_host (&table, err, sizeof (err)) != 0)
        {
            error = err;
            return std::nullopt;
        }
    }
    else if (&host->edit != &edit)
    {
        error = "carve-core's instrument host is tied to the first edit rendered";
        return std::nullopt;
    }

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

} // namespace carve::sync
