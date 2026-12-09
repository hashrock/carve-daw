#include "CoreRender.h"

#include <algorithm>
#include <optional>

#include "carve_engine.h"
#include "EngineIds.h"
#include "RenderPreroll.h"

namespace carve::sync
{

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
        if (generator.getType() == model::Generator::pluginType)
            return "an external plugin";
        if (! generator.getEffectChain().getEffects().empty())
            return "effects";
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

        auto* track = findGeneratorTrack (host.edit, generatorId);
        auto* plugin = track != nullptr ? instrumentOf (*track) : nullptr;
        if (plugin == nullptr)
        {
            ("no instrument for generator " + generatorId).copyToUTF8 (err, errLen);
            return nullptr;
        }

        auto* instance = new Instance();
        instance->plugin = plugin;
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

        float* channels[] = { left, right };
        juce::AudioBuffer<float> buffer (channels, 2, n);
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
            render (instance, nullptr, 0, l.data(), r.data(), (uint32_t) std::min<std::int64_t> (maxBlock, -i.position));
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
        std::vector<te::Clip*> ordered;
        for (auto* clip : track.getClips())
            ordered.push_back (clip);
        std::reverse (ordered.begin(), ordered.end());
        std::stable_sort (ordered.begin(), ordered.end(), [] (te::Clip* a, te::Clip* b)
                          { return a->getStartBeat() < b->getStartBeat(); });

        for (auto* clip : ordered)
        {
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

            // A note-on becomes a note when the next event for its key is
            // its own note-off, or when its key is never released in the clip
            // (it then ends with the clip). tracktion leaves out the note-off
            // of a note overlapped by another on the same key, so one
            // release ends both; such a note-on, and the release that is
            // not its own, go across as they are rather than be paired up
            // into something tracktion never sent.
            juce::Array<juce::var> notes, midi;
            std::vector<bool> paired (events.size(), false);

            auto raw = [&] (double beat, const juce::MidiMessage& message)
            {
                juce::Array<juce::var> bytes;
                for (int b = 0; b < message.getRawDataSize(); ++b)
                    bytes.add ((int) message.getRawData()[b]);
                midi.add (object ({ { "beat", beat }, { "data", bytes } }));
            };

            for (size_t i = 0; i < events.size(); ++i)
            {
                const auto [beat, message] = events[i];

                if (message->isNoteOff())
                {
                    if (! paired[i])
                        raw (beat, *message);
                    continue;
                }
                if (! message->isNoteOn())
                {
                    raw (beat, *message);
                    continue;
                }

                std::optional<size_t> next;
                for (size_t j = i + 1; j < events.size() && ! next; ++j)
                    if ((events[j].second->isNoteOn() || events[j].second->isNoteOff())
                         && events[j].second->getNoteNumber() == message->getNoteNumber())
                        next = j;

                if (next && events[*next].second->isNoteOn())
                {
                    raw (beat, *message);
                    continue;
                }

                if (next)
                    paired[*next] = true;
                auto off = next ? events[*next].first : end - start;

                // tracktion's playback releases what is still held at the
                // clip's end one sample before it (LoopingMidiNode,
                // isLastBlockOfClip), a note's own release there included.
                off = std::min (off, lastSample - start);

                notes.add (object ({ { "beat", beat },
                                     { "length", off - beat },
                                     { "note", message->getNoteNumber() },
                                     { "velocity", (int) message->getVelocity() } }));
            }

            clips.add (object ({ { "start", start }, { "length", end - start }, { "notes", notes }, { "midi", midi } }));
        }

        return clips;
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
        if (const auto why = notCarried (generator); why.isNotEmpty() && ! mute)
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
        }));
    }

    if (! song.getMasterBus().getEffectChain().getEffects().empty())
        skipped.add ("master: effects");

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
        table = { host, create, prepare, render, destroy };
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
    if (carve_engine_load (engine, juce::JSON::toString (coreSong, true).toRawUTF8(), err, sizeof (err)) != 0)
    {
        error = err;
        carve_engine_audio_free (audio);
        carve_engine_free (engine);
        return std::nullopt;
    }

    const int total = (int) std::ceil (lengthSeconds * sampleRate);
    result.audio.setSize (2, total);
    // Reaches the audio half with the song, at the start of the first block.
    carve_engine_set_playing (engine, 1);

    constexpr int block = (int) exportBlock;
    for (int at = 0; at < total; at += block)
        carve_engine_process (audio, result.audio.getWritePointer (0, at), result.audio.getWritePointer (1, at),
                              (uint32_t) std::min (block, total - at));

    carve_engine_audio_free (audio);
    carve_engine_free (engine);
    return result;
}

} // namespace carve::sync
