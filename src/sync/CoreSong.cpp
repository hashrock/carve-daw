#include "CoreSong.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <string>
#include <tuple>
#include <limits>
#include <map>
#include <set>

#include "ClipCache.h"
#include "ClipContent.h"
#include "InstrumentTypes.h"
#include "LiveSync.h"
#include "SongPlugins.h"
#include "SongTempo.h"
#include "carve_engine.h"
#include "model/AudioFormats.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/UtauSinger.h"
#include "plugins/VocalModelSinger.h"

namespace carve::sync
{

namespace
{
    // A stretch of time, in seconds.
    struct TimeRange
    {
        double start = 0.0, end = 0.0;
        double length() const  { return end - start; }
    };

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
        // Curves are read by the plugins themselves (the host) or by
        // carve-core's fader; a modifier's LFO runs in tracktion's graph.
        for (const auto& modifier : generator.getModifiers())
            if (! modifier.getAssigns().empty())
                return TRANS ("modifiers");
        return {};
    }

    // The points of a generator's volume or pan curve, as carve-core's track
    // takes them: { beat, value, curve }, in time order.
    std::vector<CarveCurvePoint> automationOf (const model::Generator& generator, const char* target)
    {
        std::vector<model::AutomationPoint> points;
        for (const auto& lane : generator.getAutomationLanes())
            if (lane.getTarget() == target)
                for (const auto& point : lane.getPoints())
                    points.push_back (point);
        std::stable_sort (points.begin(), points.end(),
                          [] (const auto& a, const auto& b) { return a.getBeat() < b.getBeat(); });

        std::vector<CarveCurvePoint> out;
        for (const auto& point : points)
            out.push_back ({ point.getBeat(), (double) point.getValue(), (double) point.getCurve() });
        return out;
    }

    //==============================================================================
    // Where tracktion kept a clip placed over `time`: its start and its
    // length, and an end made again from the two (its Clip::getPosition), so
    // a beat that goes through the tempo map comes back with the rounding
    // songs have always had.
    TimeRange storedAs (TimeRange time)
    {
        return { time.start, time.start + time.length() };
    }

    //==============================================================================
    // The WAV file carve-core reads for a clip, which only reads WAV, and not
    // every kind (8-bit, say): the
    // clip's own file if it is one, and otherwise that file decoded by the
    // JUCE reader tracktion reads it with, written as 32-bit float so that
    // carve-core gets the very samples. Kept in a cache by the source's
    // path, size and time, so a song decodes each file once. Empty, with
    // `why` filled, when it cannot be read.
    //
    // An AIFF comes out the same as in tracktion. A compressed file (FLAC,
    // CAF, MP3, ...) does not: tracktion plays those through a buffered
    // reader, and every clip of a file after its first sounds different from
    // the same audio as an AIFF (up to -10 dBFS apart, in a song with its
    // clips converted); here a lossless file plays exactly as its AIFF does.
    // tracktion's proxy file for such a file is not used either: it is made
    // in the background and may be half written.
    juce::File wavFor (const juce::File& file, juce::AudioFormatManager& formats, juce::String& why)
    {
        if (file.hasFileExtension ("wav") && carve_wav_readable (file.getFullPathName().toRawUTF8()) != 0)
            return file;

        const auto key = file.getFullPathName() + "|" + juce::String (file.getSize()) + "|"
                         + juce::String (file.getLastModificationTime().toMilliseconds());
        const auto cached = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("carve-core-clips")
                                .getChildFile (juce::String::toHexString (key.hashCode64()) + ".wav");
        if (cached.existsAsFile())
            return cached;

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels <= 0
            || reader->lengthInSamples > std::numeric_limits<int>::max())
        {
            why = TRANS ("an audio clip whose file cannot be read");
            return {};
        }
        juce::AudioBuffer<float> samples ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&samples, 0, samples.getNumSamples(), 0, true, true);

        // Written beside, then moved into place: a render on another thread
        // never reads half a file.
        cached.getParentDirectory().createDirectory();
        const auto partial = cached.getSiblingFile (cached.getFileNameWithoutExtension() + ".partial");
        {
            auto out = partial.createOutputStream();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (
                out != nullptr ? wav.createWriterFor (out.get(), reader->sampleRate, (unsigned int) reader->numChannels, 32, {}, 0) : nullptr);
            if (writer == nullptr)
            {
                why = TRANS ("an audio clip whose file cannot be decoded for it");
                return {};
            }
            // The writer owns the stream now, and deletes it.
            juce::ignoreUnused (out.release());
            writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples());
        }
        if (! partial.moveFileTo (cached))
        {
            why = TRANS ("an audio clip whose file cannot be decoded for it");
            return {};
        }
        return cached;
    }

    // An audio generator's placements as carve-core plays them: { start
    // (beats), length and offset (seconds), file }. A file tracktion would
    // stretch or repitch to the song -- one that says it is a loop, or what
    // note it is -- leaves the track out, with `why` saying so.
    std::vector<CoreAudioClip> audioClipsOf (const model::Song& song, const model::Generator& generator,
                                             const TempoSequence& tempo, juce::String& why)
    {
        // In the order a track keeps its clips: by start, the ones starting
        // together as they were added (ClipOwner's sortClips), which is the
        // order carve-core mixes them in.
        std::vector<model::AudioClip> clips;
        for (const auto& clip : song.getPlaylist().getAudioClips())
            if (clip.getGeneratorId() == generator.getId() && clip.getFile().existsAsFile() && clip.getId().isNotEmpty())
                clips.push_back (clip);
        auto startOf = [&tempo] (const model::AudioClip& clip) { return tempo.toSeconds (clip.getStart()); };
        std::stable_sort (clips.begin(), clips.end(), [&] (const auto& a, const auto& b) { return startOf (a) < startOf (b); });

        const juce::SharedResourcePointer<model::AudioFormats> formats;
        std::vector<CoreAudioClip> out;
        for (const auto& clip : clips)
        {

            // tracktion's insertClipWithState: a file with loop information
            // plays to the song's tempo, one with a root note to its key.
            if (saysItIsALoopOrANote (clip.getFile(), formats->readers))
                why = TRANS ("an audio clip stretched, looped, faded or reversed");

            const auto start = startOf (clip);
            // Once into the clip (toClipPosition), and back out of it.
            const auto time = storedAs (storedAs ({ start, start + clip.getLengthSeconds() }));
            const auto file = why.isEmpty() ? wavFor (clip.getFile(), formats->readers, why)
                                            : juce::File();
            out.push_back ({ tempo.toBeats (time.start), time.length(), clip.getOffsetSeconds(), file.getFullPathName() });
        }
        return out;
    }

    //==============================================================================
    // What tracktion's playback read out of a MIDI clip filled with `clip`,
    // kept so songs play as they did: its MidiList, in beats from the clip's start
    // (MidiList::createDefaultPlaybackMidiSequence, beatsRaw). The list
    // keeps notes, controllers and SysEx each in the order they were added
    // and sorts each by beat. It did with std::sort, which leaves events on
    // one beat in an order that is each standard library's own: a chord of
    // Slate's, whose notes draw their phases in turn, came out as another
    // sound on Linux than on a Mac. Here they stay in the order they were
    // added, everywhere.
    juce::MidiMessageSequence playbackSequenceOf (const detail::CompiledClip& clip)
    {
        constexpr int channel = 1;   // a MidiList's own

        struct Note
        {
            int number, velocity;
            double start;
            double length;
            double getBeatPosition() const  { return start; }
            double getEndBeat() const       { return start + length; }
        };
        struct Controller
        {
            double beat;
            int type, value;
            double getBeatPosition() const  { return beat; }
        };
        struct Sysex
        {
            double beat;
            juce::MidiMessage message;
            double getBeatPosition() const  { return beat; }
        };

        // As MidiNote and the rest read them back from the list's tree.
        std::vector<Note> notes;
        for (const auto& n : clip.notes)
            notes.push_back ({ juce::jlimit (0, 127, n.pitch), juce::jlimit (0, 127, n.velocity), n.startBeats,
                               std::max (0.0, n.lengthBeats) });
        std::vector<Controller> controllers;
        for (const auto& c : clip.controllers)
            controllers.push_back ({ c.beat, c.type, c.value });
        std::vector<Sysex> sysexes;
        for (const auto& t : clip.triggers)
            sysexes.push_back ({ t.startBeats,
                                 juce::MidiMessage::createSysExMessage (t.data.getData(), (int) t.data.getSize()) });

        // MidiList::sortMidiEventsByTime, over pointers in the order added.
        auto sorted = [] (const auto& events)
        {
            using Event = typename std::decay_t<decltype (events)>::value_type;
            std::vector<const Event*> out;
            for (const auto& e : events)
                out.push_back (&e);
            std::stable_sort (out.begin(), out.end(), [] (const Event* a, const Event* b) { return a->getBeatPosition() < b->getBeatPosition(); });
            return out;
        };
        const auto sortedNotes = sorted (notes);
        const auto sortedControllers = sorted (controllers);
        const auto sortedSysexes = sorted (sysexes);

        // getFirstBeatNumber and getLastBeatNumber: the first and last of
        // each sorted list (the last note by its start, then its end).
        auto first = std::numeric_limits<double>::max();
        if (! sortedNotes.empty())        first = std::min (first, sortedNotes.front()->start);
        if (! sortedControllers.empty())  first = std::min (first, sortedControllers.front()->beat);
        if (! sortedSysexes.empty())      first = std::min (first, sortedSysexes.front()->beat);
        double last = 0.0;
        if (! sortedNotes.empty())        last = std::max (last, sortedNotes.back()->getEndBeat());
        if (! sortedControllers.empty())  last = std::max (last, sortedControllers.back()->beat);
        if (! sortedSysexes.empty())      last = std::max (last, sortedSysexes.back()->beat);
        const auto overlapAllowance = 0.5;
        const auto firstNoteBeat = first - overlapAllowance;
        const auto lastNoteBeat = last + overlapAllowance;

        juce::MidiMessageSequence sequence;
        auto addController = [&sequence] (const Controller& c)
        {
            const auto time = c.beat;
            if (juce::isPositiveAndBelow (c.type, 128))
                sequence.addEvent (juce::MidiMessage::controllerEvent (channel, c.type, c.value >> 7), time);
            else if (c.type == detail::controllerType::pitchWheel)
                sequence.addEvent (juce::MidiMessage::pitchWheel (channel, c.value), time);
            else if (c.type == detail::controllerType::channelPressure)
                sequence.addEvent (juce::MidiMessage::channelPressureChange (channel, c.value >> 7), time);
            else if (c.type == detail::controllerType::aftertouch)
                sequence.addEvent (juce::MidiMessage::aftertouchChange (channel, 0, c.value >> 7), time);
            else if (c.type == detail::controllerType::programChange)
                sequence.addEvent (juce::MidiMessage::programChange (channel, c.value >> 7), time);
        };

        // Controllers first; of those before the notes, the first of each type.
        juce::Array<int> doneControllers;
        for (const auto* c : sortedControllers)
            if (c->beat < firstNoteBeat && ! doneControllers.contains (c->type))
            {
                addController (*c);
                doneControllers.add (c->type);
            }
        for (const auto* c : sortedControllers)
            if (c->beat >= firstNoteBeat && c->beat < lastNoteBeat)
                addController (*c);

        // A note struck again on its key before it ends gets no release:
        // the next strike stands in for it.
        for (size_t i = 0; i < sortedNotes.size(); ++i)
        {
            const auto& note = *sortedNotes[i];
            if (note.start >= lastNoteBeat)
                break;

            const auto end = note.getEndBeat();
            bool useNoteUp = true;
            for (size_t j = i + 1; j < sortedNotes.size(); ++j)
            {
                const auto s = sortedNotes[j]->start;
                if (s >= lastNoteBeat || s >= end)
                    break;
                if (sortedNotes[j]->number == note.number)
                {
                    useNoteUp = false;
                    break;
                }
            }

            if (end <= firstNoteBeat || note.length <= 0.00001)
                continue;

            const auto down = note.start;
            const auto velocity = (juce::uint8) note.velocity;
            if (useNoteUp)
            {
                const auto up = end;
                if (up > down && up > 0.0)
                {
                    sequence.addEvent (juce::MidiMessage::noteOn (channel, note.number, velocity), std::max (0.0, down));
                    sequence.addEvent (juce::MidiMessage::noteOff (channel, note.number), up);
                }
            }
            else if (down >= 0.0)
            {
                sequence.addEvent (juce::MidiMessage::noteOn (channel, note.number, velocity), down);
            }
        }

        for (const auto* s : sortedSysexes)
            if (s->beat >= firstNoteBeat && s->beat < lastNoteBeat)
                sequence.addEvent (s->message, s->beat);

        return sequence;
    }

    // One compiled clip as carve-core plays it: where tracktion's MIDI clip
    // for it sits, and everything in it -- notes, controllers and SysEx
    // triggers alike -- as MIDI bytes, so that every instrument gets what it
    // would get from tracktion.
    CoreClip midiClipOf (const detail::CompiledClip& clip, const TempoSequence& tempo, double sampleRate)
    {
        // As tracktion placed a MIDI clip and read its start and end beats
        // back: through the tempo map, the clip, and back.
        const auto time = storedAs ({ tempo.toSeconds (clip.startBeat),
                                      tempo.toSeconds (clip.startBeat + clip.lengthBeats) });
        const auto start = tempo.toBeats (time.start);
        const auto end = tempo.toBeats (time.end);

        const auto endSample = (std::int64_t) std::llround (tempo.toSeconds (end) * sampleRate);
        const auto lastSample = tempo.toBeats ((double) (endSample - 1) / sampleRate);
        // One sample before the clip end, in beats, as tracktion measured it.
        const auto oneSample = end - tempo.toBeats (tempo.toSeconds (end) - 1.0 / sampleRate);

        // Only what plays inside the clip: tracktion's playback releases
        // whatever is still held at its end.
        const auto sequence = playbackSequenceOf (clip);
        std::vector<std::pair<double, const juce::MidiMessage*>> events;
        for (int i = 0; i < sequence.getNumEvents(); ++i)
        {
            const auto& message = sequence.getEventPointer (i)->message;
            const auto beat = message.getTimeStamp();   // from the clip start: a compiled clip has no offset
            if (! message.isMetaEvent() && beat >= 0.0 && start + beat < end)
                events.emplace_back (beat, &message);
        }

        // Everything goes across as MIDI bytes, in the sequence's order:
        // pairing note-ons with releases into notes would lose that order,
        // which instruments can hear -- and tracktion leaves out the
        // release of a note overlapped by another on its key.
        CoreClip out;
        out.start = start;
        out.length = end - start;
        out.midi.reserve ((size_t) events.size());
        out.bytes.reserve ((size_t) events.size() * 3);
        auto raw = [&out] (double beat, const juce::MidiMessage& message)
        {
            const auto size = (std::uint32_t) message.getRawDataSize();
            out.midi.push_back ({ beat, (std::uint32_t) out.bytes.size(), size });
            out.bytes.insert (out.bytes.end(), message.getRawData(), message.getRawData() + size);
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
            for (int ch = 1; ch <= 16; ++ch)
                if (held[(size_t) ch][(size_t) key])
                {
                    raw (lastSample - start, juce::MidiMessage::noteOff (ch, key));
                    channelHeld[(size_t) ch] = true;
                }
        for (int ch = 1; ch <= 16; ++ch)
            if (channelHeld[(size_t) ch])
            {
                raw (lastSample - start, juce::MidiMessage::controllerEvent (ch, 66, 0));
                raw (lastSample - start, juce::MidiMessage::controllerEvent (ch, 64, 0));
            }

        return out;
    }

    // A generator's clips, in the order tracktion merges them, which decides
    // what plays first when two clips have events on the same sample: by
    // start, and of clips starting together the one added last first
    // (CombiningNode::addInput puts a clip ahead of those that start where
    // it does). Added in playlist order.
    std::vector<CoreClip> midiClipsOf (const model::Song& song, const model::Generator& generator, const TempoSequence& tempo,
                                       double sampleRate, const Listening& listening, CoreInstances& instances,
                                       ClipCache* clipCache, double auditionLoopBeats)
    {
        // A singer's triggers name the notes its singer prepares: the pass
        // made last, unless something it reads has changed since
        // (compileClipsPreparing), so a song built again re-plans nothing.
        const auto singer = instances.singer (generator.getId());

        const auto* audition = listening.audition ? &*listening.audition : nullptr;

        // Every other generator's clips are its patterns and placements and
        // the song's tempo alone, which the cache watches. A singer's depend
        // on its instance as well (which may come later than its tree): not
        // kept.
        const auto content = findNoteContent (generator.getType());
        const bool keepable = clipCache != nullptr && singer.utau == nullptr && singer.vocalModel == nullptr
                              && content != NoteContent::voicebankTriggers && content != NoteContent::modelledTriggers;
        ClipCache::Listening heard;
        if (keepable)
        {
            heard.sampleRate = sampleRate;
            heard.audition = audition != nullptr;
            if (audition != nullptr)
            {
                if (const auto* entry = audition->findEntry (generator.getId()))
                    heard.auditionedPattern = entry->patternId;
                heard.auditionLoopBeats = auditionLoopBeats;
            }
            if (const auto* kept = clipCache->find (song, generator, heard))
                return *kept;
        }

        const auto treeKey = clipCache != nullptr ? clipCache->passKey (song, generator) : std::nullopt;
        const auto compiled = detail::compileClipsPreparing (song, generator, tempo, singer.utau, singer.vocalModel, audition,
                                                             auditionLoopBeats, treeKey ? &*treeKey : nullptr);

        std::vector<CoreClip> clips;
        for (const auto& clip : compiled)
            clips.push_back (midiClipOf (clip, tempo, sampleRate));

        std::vector<int> ordered;
        for (int c = (int) clips.size(); --c >= 0;)
            ordered.push_back (c);
        std::stable_sort (ordered.begin(), ordered.end(), [&] (int a, int b)
                          { return clips[(size_t) a].start < clips[(size_t) b].start; });

        std::vector<CoreClip> out;
        out.reserve (clips.size());
        for (auto index : ordered)
            out.push_back (std::move (clips[(size_t) index]));
        if (keepable)
            clipCache->keep (song, generator, heard, out);
        return out;
    }

    //==============================================================================
    // What carve-core needs to play one of Carve's effects or instruments
    // itself (carve-core/src/native.rs): its type, the sidechain's wires,
    // what it reads beside its audio, and in "settings" its parameters'
    // curves (a generator's plugins only: the lanes are the generator's, and
    // `target` says whose they are: the effect's id, or
    // AutomationLane::instrumentTarget) and the song's tempo for a type that
    // follows it, for a ducker (`effect`) the times its kick's notes start
    // (as events), and the type's patch (NativePlugin::patch). The knobs
    // themselves are not here: carve-core reads them live from the plugin's
    // tree (CoreRender.cpp, bind), so turning one changes nothing here. The settings are handed to a plugin that plays
    // on (native.rs, adopt), so a kick note moved while the song plays moves
    // the ducking with it.
    void describeNative (CorePluginSpec& spec, const plugins::NativePlugin& native, const juce::ValueTree& state,
                         const model::Song& song, const TempoSequence& tempo, const Audition* audition,
                         const juce::String& generatorId, const juce::String& target, const model::Effect* effect,
                         const juce::String& sidechain)
    {
        const auto type = state[model::ids::type].toString();
        spec.kind = CARVE_PLUGIN_NATIVE;
        spec.plugin = type;

        if (sidechain.isNotEmpty())
        {
            // A song's own wires (from before Carve set them itself), or the
            // ones tracktion guessed for a plugin given a source and none.
            auto wires = plugins::sidechainWiresOf (state);
            if (wires.empty())
                wires = plugins::guessSidechainWires (native.inputChannels);
            spec.wires.emplace();
            for (const auto& w : wires)
                spec.wires->emplace_back (w.source, w.dest);
        }
        if (native.inputs != nullptr)
            for (const auto v : native.inputs (sidechain.isNotEmpty()))
                spec.inputs.push_back ((double) v);

        if (const auto generator = generatorId.isNotEmpty() ? song.findGenerator (generatorId) : std::nullopt)
        {
            const auto parameters = plugins::corePluginParameters (type);
            for (size_t p = 0; p < parameters.size(); ++p)
            {
                CorePluginSpec::Curve curve;
                for (const auto& lane : generator->getAutomationLanes())
                    if (lane.getTarget() == target && lane.getParam() == parameters[p].id)
                        for (const auto& point : lane.getPoints())
                            curve.points.push_back ({ song.secondsFromBeats (point.getBeat()), (double) point.getValue(),
                                                      (double) point.getCurve() });
                if (curve.points.empty())
                    continue;
                curve.param = (int) p;
                const auto range = kernels::automationRangeOf (parameters[p], curve.points, [] (const auto& point) { return point.value; });
                curve.start = range.getStart();
                curve.end = range.getEnd();
                spec.automation.push_back (std::move (curve));
            }
        }
        if (native.readsTempo)
        {
            spec.tempo.emplace();
            for (const auto& [start, bpm] : tempo.tempoSteps())
                spec.tempo->emplace_back (start, bpm);
        }
        // As the hosted path's port hands them over (Ducker::PortBridge): a
        // time and the seconds a beat lasts, in turn.
        if (const auto triggers = effect != nullptr ? duckerTriggersOf (song, *effect, tempo, audition) : std::nullopt)
            for (const auto& trigger : *triggers)
            {
                spec.events.push_back (trigger.time);
                spec.events.push_back (trigger.secondsPerBeat);
            }
        if (native.patch != nullptr)
        {
            // What an instrument plays from that its generator holds, not
            // its tree (a sampler's sounds, an SF2 player's font).
            plugins::InstrumentSources sources;
            if (const auto generator = generatorId.isNotEmpty() && effect == nullptr ? song.findGenerator (generatorId) : std::nullopt)
            {
                sources.sounds = samplerSoundsOf (*generator);
                sources.soundFont = generator->getSoundFontFile();
                sources.bank = generator->getSoundFontBank();
                sources.program = generator->getSoundFontProgram();
                sources.sfz = generator->getSfzFile();
                // As LiveSync hands them to setBreakSource: repitched to the
                // song's opening tempo. (Only a break slicer's patch reads
                // them.)
                sources.breakFile = generator->getBreakFile();
                sources.breakSlices = generator->getBreakSlices();
                if (generator->isBreakRepitched())
                {
                    sources.breakBeats = generator->getBreakBars() * song.getTimeSigAt (0.0).getBeatsPerBar();
                    sources.breakBpm = song.getTempo();
                }
            }
            spec.patch = native.patch (state, sources);
        }
    }

    // A chain's effects as carve-core specs, in the chain's order; bypassed
    // ones -- and all of a chain not heard -- left out, as tracktion leaves
    // them out. `sidechainOf`: the generator an effect hears, or empty.
    // Carve's own effects that carve-core plays itself are "native"
    // (describeNative); the rest -- external plugins, and types not moved
    // to carve-core yet -- "hosted", played through this app's host.
    template <typename SidechainOf>
    std::vector<CorePluginSpec> effectsOf (const model::Song& song, const TempoSequence& tempo, const Audition* audition,
                                           CoreInstances& instances,
                                           const std::vector<model::Effect>& chain, bool heard, const char* ownerKind,
                                           const juce::String& ownerId, SidechainOf&& sidechainOf)
    {
        std::vector<CorePluginSpec> effects;
        if (! heard)
            return effects;
        const bool ofGenerator = ownerKind != nullptr && juce::String (ownerKind) == "generator";
        for (const auto& effect : chain)
        {
            if (! effect.isEnabled() || effect.getId().isEmpty())
                continue;
            CorePluginSpec spec;
            spec.effect = effect.getId();
            if (ofGenerator)
                spec.generator = ownerId;
            else if (ownerKind != nullptr)
                spec.bus = ownerId;
            spec.sidechain = sidechainOf (effect);
            if (const auto ref = instances.effect (ownerId, effect.getId()); ref.hosted == nullptr && ref.state.isValid())
                if (const auto* native = plugins::nativeEffect (ref.state[model::ids::type].toString()))
                    describeNative (spec, *native, ref.state, song, tempo, audition, ofGenerator ? ownerId : juce::String(),
                                    effect.getId(), &effect, spec.sidechain);
            effects.push_back (std::move (spec));
        }
        return effects;
    }

    // A generator's instrument as carve-core plays it: one of Carve's that
    // carve-core plays itself is "native" (describeNative), the rest --
    // external plugins, and types not moved to carve-core yet -- "hosted",
    // played through this app's host.
    CorePluginSpec instrumentOf (const model::Song& song, const TempoSequence& tempo, const Audition* audition,
                                 CoreInstances& instances, const model::Generator& generator)
    {
        CorePluginSpec spec;
        spec.generator = generator.getId();
        if (const auto ref = instances.instrument (generator.getId()); ref.hosted == nullptr && ref.state.isValid())
            if (const auto* native = plugins::nativeInstrument (ref.state[model::ids::type].toString()))
                describeNative (spec, *native, ref.state, song, tempo, audition, generator.getId(),
                                model::AutomationLane::instrumentTarget, nullptr, {});
        return spec;
    }

    // The generator the first of `effects` that hears a track left out
    // hears, or empty.
    juce::String hearsLeftOut (const std::vector<CorePluginSpec>& effects, std::map<juce::String, juce::String>& whyOf)
    {
        for (const auto& effect : effects)
            if (effect.sidechain.isNotEmpty() && whyOf[effect.sidechain].isNotEmpty())
                return effect.sidechain;
        return {};
    }
}

// See CoreSong.h. As tracktion_LoopInfo.cpp's init reads it, with JUCE's
// readers, as the format the file's name says.
bool saysItIsALoopOrANote (const juce::File& file, juce::AudioFormatManager& readers)
{
    auto* format = readers.findFormatForFileExtension (file.getFileExtension());
    if (format == nullptr)
        return false;
    std::unique_ptr<juce::AudioFormatReader> reader;
    if (auto in = file.createInputStream())
        reader.reset (format->createReaderFor (in.release(), true));
    if (reader == nullptr || reader->sampleRate <= 0.0)
        return false;

    using Wav = juce::WavAudioFormat;
    using Aiff = juce::AiffAudioFormat;
    const auto& meta = reader->metadataValues;
    const auto seconds = (double) reader->lengthInSamples / reader->sampleRate;
    int rootNote = -1, numerator = 0, denominator = 0;
    double beats = 0.0, bpm = 0.0;
    bool oneShot = false;

    auto readAcid = [&]
    {
        rootNote = meta[Wav::acidRootSet] == "1" ? meta[Wav::acidRootNote].getIntValue() : -1;
        beats = meta[Wav::acidBeats].getDoubleValue();
        oneShot = meta[Wav::acidOneShot] == "1";
        numerator = meta[Wav::acidNumerator].getIntValue();
        denominator = meta[Wav::acidDenominator].getIntValue();
        bpm = beats * 60.0 / seconds;
    };

    // A LOOPINFO tracktion wrote into the file itself.
    auto readOwn = [&] (const juce::String& xml)
    {
        if (auto parsed = juce::parseXML (xml))
        {
            const auto tree = juce::ValueTree::fromXml (*parsed);
            rootNote = tree.getProperty ("rootNote", -1);
            beats = tree.getProperty ("numBeats", 0.0);
            oneShot = tree.getProperty ("oneShot", false);
            numerator = tree.getProperty ("numerator", 0);
            denominator = tree.getProperty ("denominator", 0);
            bpm = tree.getProperty ("bpm", 0.0);
        }
    };

    if (dynamic_cast<Aiff*> (format) != nullptr)
    {
        rootNote = meta[Aiff::appleRootSet] == "1" ? meta[Aiff::appleRootNote].getIntValue() : -1;
        oneShot = meta[Aiff::appleOneShot] == "1";
        denominator = meta[Aiff::appleDenominator].getIntValue();
        numerator = meta[Aiff::appleNumerator].getIntValue();
        beats = meta[Aiff::appleBeats].getDoubleValue();
        bpm = beats * 60.0 / seconds;
    }
    else if (dynamic_cast<Wav*> (format) != nullptr)
    {
        // A sampler's unity note is read and then overwritten by the ACID
        // one, so it is not a note here.
        if (const auto own = meta[Wav::tracktionLoopInfo]; own.isNotEmpty())
            readOwn (own);
        else
            readAcid();
    }
   #if JUCE_MAC || JUCE_IOS
    else if (dynamic_cast<juce::CoreAudioFormat*> (format) != nullptr)
    {
        if (const auto own = meta[Wav::tracktionLoopInfo]; own.isNotEmpty())
            readOwn (own);
        else
        {
            const juce::String tempoText = meta["tempo"];
            bpm = tempoText.getDoubleValue();
            if (tempoText.isNotEmpty())
                beats = seconds / 60.0 * bpm;
            if (meta["beat count"].isNotEmpty() && juce::exactlyEqual (bpm, 0.0))
            {
                beats = meta["beat count"].getIntValue();
                bpm = beats / seconds / 60.0;
            }
            if (const juce::String timeSig (meta["time signature"]); timeSig.isNotEmpty())
            {
                denominator = timeSig.upToFirstOccurrenceOf ("/", false, false).getIntValue();
                numerator = timeSig.fromFirstOccurrenceOf ("/", false, false).getIntValue();
            }
            // A key of any name gives the clip a root note.
            if (meta["key signature"].isNotEmpty())
                rootNote = 0;
        }
    }
   #endif
    else if (meta.containsKey (Wav::acidBeats) || meta.containsKey (Wav::acidNumerator))
    {
        readAcid();
    }
    else if (meta.containsKey ("MidiUnityNote") && meta["MidiUnityNote"].getIntValue() > 0)
    {
        rootNote = meta["MidiUnityNote"].getIntValue();
    }

    if (rootNote != -1 || (! oneShot && beats > 0.0 && denominator > 0 && numerator > 0))
        return true;

    // With no tempo of its own, tracktion guessed one (LoopInfo::deduceTempo):
    // from a cue labelled "Tempo: 120", or a number in the file's name ("loop
    // 120bpm"), and took it for a 4/4 loop if that makes whole bars of it.
    if (static_cast<float> (bpm) >= 0.001f)
        return false;

    std::optional<float> tempo;
    if (const auto cue = meta["CueLabel0Text"]; cue.contains ("Tempo:"))
        if (const auto value = cue.fromFirstOccurrenceOf ("Tempo: ", false, false).getFloatValue(); value >= 50 && value <= 250)
            tempo = value;

    if (! tempo)
    {
        const auto name = file.getFileNameWithoutExtension().replace (" ", "_").replace ("-", "_");
        auto tokens = juce::StringArray::fromTokens (name, "_", "");
        std::reverse (tokens.strings.begin(), tokens.strings.end());

        for (auto token : tokens)
        {
            if (! token.containsIgnoreCase ("bpm"))
                continue;
            token = token.replace ("bpm", "", true).trim();
            while (token.startsWith ("0"))
                token = token.substring (1);
            if (const auto value = token.getIntValue(); value > 50 && value < 250 && juce::String (value) == token)
            {
                tempo = (float) value;
                break;
            }
        }

        if (! tempo)
            for (auto token : tokens)
            {
                const auto value = token.getIntValue();   // before the zeros go, as tracktion has it
                while (token.startsWith ("0"))
                    token = token.substring (1);
                if (value > 50 && value < 250 && juce::String (value) == token)
                {
                    tempo = (float) value;
                    break;
                }
            }
    }

    if (! tempo)
        return false;

    const auto guessedBeats = *tempo / 60 * seconds;
    const auto rem = std::fmod (guessedBeats, 4.0f);
    return ! (rem < 0.0f || (rem > 0.1f && rem < 3.9f) || rem > 4.0f) && guessedBeats > 0.0;
}

CoreSong coreSongOf (const model::Song& song, double sampleRate, const Listening& listening, CoreInstances& instances,
                     juce::StringArray& skipped, ClipCache* clipCache)
{
    const auto generators = song.getGenerators();
    const auto tempo = tempoSequenceOf (song);
    const auto* audition = listening.audition ? &*listening.audition : nullptr;
    const auto auditionLoopBeats = audition != nullptr ? auditionLengthBeats (song, *audition) : 0.0;
    if (clipCache != nullptr)
        clipCache->watch (song);

    // A generator that plays nothing (a visual one) has no track, in
    // tracktion or here.
    std::set<juce::String> sounding;
    for (const auto& generator : song.getSoundingGenerators())
        sounding.insert (generator.getId());

    // A soloed group is its members soloed (see applyMixerState); the
    // busses themselves are solo-isolated.
    auto soloed = [&song] (const model::Generator& generator)
    {
        const auto group = song.findGroup (generator.getGroupId());
        return generator.isSoloed() || (group && group->isSoloed());
    };
    bool anySolo = false;
    for (const auto& g : generators)
        anySolo = anySolo || soloed (g);

    // The generator a generator's effect hears:
    // one that names no sounding generator hears nothing, and a ducker
    // follows its source's notes rather than its sound.
    auto sidechainOf = [&sounding] (const model::Effect& effect) -> juce::String
    {
        const auto source = effect.getSidechainSourceId();
        return ! effect.isDucker() && sounding.count (source) > 0 ? source : juce::String();
    };
    auto noSidechain = [] (const model::Effect&) { return juce::String(); };

    // A sound this does not carry yet leaves the track out, said so, rather
    // than played wrong -- and so does a sidechain that hears such a track.
    std::map<juce::String, juce::String> whyOf;
    std::map<juce::String, std::vector<CorePluginSpec>> effectsOfGenerator;
    std::map<juce::String, std::vector<CoreAudioClip>> audioClipsOfGenerator;
    for (const auto& generator : generators)
        if (sounding.count (generator.getId()) > 0)
        {
            auto why = notCarried (generator);
            effectsOfGenerator[generator.getId()] = effectsOf (song, tempo, audition, instances, generator.getEffectChain().getEffects(), true, "generator",
                                                               generator.getId(), sidechainOf);
            audioClipsOfGenerator[generator.getId()] = generator.isAudio() ? audioClipsOf (song, generator, tempo, why)
                                                                           : std::vector<CoreAudioClip>();
            whyOf[generator.getId()] = why;
        }
    for (bool changed = true; changed;)
    {
        changed = false;
        for (auto& [id, effects] : effectsOfGenerator)
            if (whyOf[id].isEmpty() && hearsLeftOut (effects, whyOf).isNotEmpty())
            {
                whyOf[id] = TRANS ("a sidechain from a track left out");
                changed = true;
            }
    }

    // The busses, as carve-core takes them. One whose effects hear a track
    // left out is left out with what plays through it.
    CoreSong out;
    std::map<juce::String, juce::String> busWhy;
    for (const auto& group : song.getGroups())
    {
        const auto effects = effectsOf (song, tempo, audition, instances, group.getEffectChain().getEffects(), true, "bus", "group:" + group.getId(), noSidechain);
        if (hearsLeftOut (effects, whyOf).isNotEmpty())
            busWhy[group.getId()] = TRANS ("a group with a sidechain from a track left out");
        out.groups.push_back ({ false, group.getId(), group.getName(), (double) group.getVolumeDb(), (double) group.getPan(),
                                group.isMuted(), effects });
    }
    for (const auto& ret : song.getReturns())
    {
        const auto effects = effectsOf (song, tempo, audition, instances, ret.getEffectChain().getEffects(), true, "bus", "return:" + ret.getId(), noSidechain);
        if (hearsLeftOut (effects, whyOf).isNotEmpty())
            busWhy[ret.getId()] = TRANS ("a return with a sidechain from a track left out");
        // A return's fader has no pan law (linear), as under tracktion.
        out.returns.push_back ({ true, ret.getId(), ret.getName(), (double) ret.getVolumeDb(), 0.0, ret.isMuted(), effects });
    }
    for (const auto& generator : generators)
    {
        auto& why = whyOf[generator.getId()];
        if (why.isEmpty())
            why = busWhy[generator.getGroupId()];
        for (const auto& send : generator.getSends())
            if (why.isEmpty())
                why = busWhy[send.getReturnId()];
    }

    for (const auto& generator : generators)
    {
        if (sounding.count (generator.getId()) == 0)
            continue;

        auto mute = generator.isMuted() || (anySolo && ! soloed (generator));
        const auto& why = whyOf[generator.getId()];
        const auto& effects = effectsOfGenerator[generator.getId()];
        if (why.isNotEmpty() && ! mute)
        {
            skipped.add (generator.getName() + ": " + why);
            mute = true;
        }

        CoreTrack track;
        track.id = generator.getId();
        track.name = generator.getName();
        // An audio generator only plays its clips, over silence.
        if (generator.isAudio())
            track.instrument.kind = CARVE_PLUGIN_SILENCE;
        else
            track.instrument = instrumentOf (song, tempo, audition, instances, generator);
        track.volumeDb = (double) generator.getVolumeDb();
        track.pan = (double) generator.getPan();
        track.volumeAutomation = automationOf (generator, model::AutomationLane::volumeTarget);
        track.panAutomation = automationOf (generator, model::AutomationLane::panTarget);
        track.mute = mute;
        if (! generator.isAudio())
            track.clips = midiClipsOf (song, generator, tempo, sampleRate, listening, instances, clipCache, auditionLoopBeats);
        track.effects = effects;
        track.audioClips = std::move (audioClipsOfGenerator[generator.getId()]);
        for (const auto& send : generator.getSends())
            track.sends.push_back ({ send.getReturnId(), (double) send.getGainDb() });
        // A group's bus, or the master: a group
        // id naming no group is no group.
        if (const auto group = generator.getGroupId(); group.isNotEmpty() && song.findGroup (group))
            track.group = group;
        out.tracks.push_back (std::move (track));
    }

    // One chain in tracktion, two here: the master's effects, then the
    // mastering chain's, heard only in mastering mode.
    auto masterEffects = effectsOf (song, tempo, audition, instances, song.getMasterBus().getEffectChain().getEffects(), true, nullptr, {}, noSidechain);
    for (auto& effect : effectsOf (song, tempo, audition, instances, song.getMasteringChain().getEffectChain().getEffects(),
                                   listening.mastering, nullptr, {}, noSidechain))
        masterEffects.push_back (std::move (effect));
    if (const auto source = hearsLeftOut (masterEffects, whyOf); source.isNotEmpty())
    {
        skipped.add (TRANS ("Master effects") + ": " + TRANS ("a sidechain from a track left out"));
        masterEffects.clear();
    }
    if (listening.monitors)
        for (const auto* id : { referencePlayerEffectId, masterAnalyzerEffectId })
        {
            CorePluginSpec monitor;
            monitor.effect = id;
            masterEffects.push_back (std::move (monitor));
        }

    for (const auto& change : song.getTempoChanges())
        out.tempoChanges.emplace_back (change.getStartBeat(), change.getBpm());

    out.bpm = song.getTempo();
    out.sampleRate = sampleRate;
    out.tail = 1.0;
    out.masterVolumeDb = (double) song.getMasterBus().getVolumeDb();
    out.equalPower = song.getPanLaw() == model::Song::PanLaw::equalPower;
    out.masterEffects = std::move (masterEffects);
    return out;
}

//==============================================================================
namespace
{
    juce::var exact (double value)
    {
        return plugins::exactNumber (value);
    }

    juce::var specJson (const CorePluginSpec& spec)
    {
        auto* o = new juce::DynamicObject();
        juce::var keep (o);
        o->setProperty ("type", spec.kind == CARVE_PLUGIN_SILENCE ? "silence" : spec.kind == CARVE_PLUGIN_NATIVE ? "native" : "hosted");
        for (const auto& [key, value] : { std::pair<const char*, const juce::String*> { "plugin", &spec.plugin },
                                          { "generator", &spec.generator },
                                          { "effect", &spec.effect },
                                          { "bus", &spec.bus },
                                          { "sidechain", &spec.sidechain } })
            if (value->isNotEmpty())
                o->setProperty (key, *value);
        if (spec.wires)
        {
            juce::Array<juce::var> wires;
            for (const auto& [source, dest] : *spec.wires)
                wires.add (juce::Array<juce::var> { source, dest });
            o->setProperty ("wires", wires);
        }
        if (! spec.inputs.empty())
        {
            juce::Array<juce::var> inputs;
            for (auto v : spec.inputs)
                inputs.add (exact (v));
            o->setProperty ("inputs", inputs);
        }

        auto* settings = new juce::DynamicObject();
        juce::var keepSettings (settings);
        if (! spec.automation.empty())
        {
            juce::Array<juce::var> curves;
            for (const auto& curve : spec.automation)
            {
                juce::Array<juce::var> points;
                for (const auto& p : curve.points)
                    points.add (object ({ { "s", exact (p.seconds) }, { "v", exact (p.value) }, { "c", exact (p.curve) } }));
                curves.add (object ({ { "param", curve.param },
                                      { "range", juce::Array<juce::var> { exact (curve.start), exact (curve.end) } },
                                      { "points", points } }));
            }
            settings->setProperty ("automation", curves);
        }
        if (spec.tempo)
        {
            juce::Array<juce::var> steps;
            for (const auto& [start, bpm] : *spec.tempo)
                steps.add (juce::Array<juce::var> { exact (start), exact (bpm) });
            settings->setProperty ("tempo", steps);
        }
        if (! spec.events.empty())
        {
            juce::Array<juce::var> events;
            for (auto v : spec.events)
                events.add (exact (v));
            settings->setProperty ("events", events);
        }
        if (! spec.patch.isVoid())
            settings->setProperty ("patch", spec.patch);
        if (settings->getProperties().size() > 0)
            o->setProperty ("settings", keepSettings);
        return keep;
    }

    juce::Array<juce::var> specsJson (const std::vector<CorePluginSpec>& specs)
    {
        juce::Array<juce::var> out;
        for (const auto& spec : specs)
            out.add (specJson (spec));
        return out;
    }

    juce::Array<juce::var> curveJson (const std::vector<CarveCurvePoint>& points)
    {
        juce::Array<juce::var> out;
        for (const auto& p : points)
            out.add (object ({ { "beat", p.beat }, { "value", p.value }, { "curve", p.curve } }));
        return out;
    }
}

juce::var coreSongJson (const CoreSong& song)
{
    juce::Array<juce::var> tracks, groups, returns, tempoChanges;
    for (const auto& t : song.tracks)
    {
        juce::Array<juce::var> clips, audioClips, sends;
        for (const auto& clip : t.clips)
        {
            juce::Array<juce::var> midi;
            for (const auto& m : clip.midi)
            {
                juce::Array<juce::var> bytes;
                for (std::uint32_t b = 0; b < m.size; ++b)
                    bytes.add ((int) clip.bytes[m.offset + b]);
                midi.add (object ({ { "beat", m.beat }, { "data", bytes } }));
            }
            clips.add (object ({ { "start", clip.start }, { "length", clip.length }, { "notes", juce::Array<juce::var>() }, { "midi", midi } }));
        }
        for (const auto& c : t.audioClips)
            audioClips.add (object ({ { "start", c.start }, { "length", c.length }, { "offset", c.offset }, { "file", c.file } }));
        for (const auto& send : t.sends)
            sends.add (object ({ { "to", send.to }, { "gainDb", send.gainDb } }));
        auto spec = object ({
            { "id", t.id },
            { "name", t.name },
            { "instrument", specJson (t.instrument) },
            { "volumeDb", t.volumeDb },
            { "pan", t.pan },
            { "volumeAutomation", curveJson (t.volumeAutomation) },
            { "panAutomation", curveJson (t.panAutomation) },
            { "mute", t.mute },
            { "clips", clips },
            { "effects", specsJson (t.effects) },
            { "audioClips", audioClips },
            { "sends", sends },
        });
        if (t.group.isNotEmpty())
            spec.getDynamicObject()->setProperty ("group", t.group);
        tracks.add (spec);
    }
    for (const auto& g : song.groups)
        groups.add (object ({ { "id", g.id }, { "name", g.name }, { "volumeDb", g.volumeDb }, { "pan", g.pan },
                              { "mute", g.mute }, { "effects", specsJson (g.effects) } }));
    for (const auto& r : song.returns)
        returns.add (object ({ { "id", r.id }, { "name", r.name }, { "volumeDb", r.volumeDb }, { "mute", r.mute },
                               { "panLaw", "linear" }, { "effects", specsJson (r.effects) } }));
    for (const auto& [beat, bpm] : song.tempoChanges)
        tempoChanges.add (object ({ { "beat", beat }, { "bpm", bpm } }));

    return object ({
        { "bpm", song.bpm },
        { "sampleRate", song.sampleRate },
        { "tail", song.tail },
        { "masterVolumeDb", song.masterVolumeDb },
        { "panLaw", song.equalPower ? "equalPower" : "linear" },
        { "tempoChanges", tempoChanges },
        { "tracks", tracks },
        { "groups", groups },
        { "returns", returns },
        { "masterEffects", specsJson (song.masterEffects) },
    });
}

//==============================================================================
namespace
{
    // carve_song.h's description of a CoreSong, pointing into it (and into
    // the arrays kept here): valid while both live.
    class SongDesc
    {
    public:
        explicit SongDesc (const CoreSong& song)
        {
            // Sized first, so that nothing pointed into moves.
            size_t numSpecs = song.masterEffects.size(), numClips = 0;
            for (const auto& t : song.tracks)
            {
                numSpecs += 1 + t.effects.size();
                numClips += t.clips.size();
            }
            for (const auto* busses : { &song.groups, &song.returns })
                for (const auto& b : *busses)
                    numSpecs += b.effects.size();
            specs.reserve (numSpecs);
            clips.reserve (numClips);

            for (const auto& t : song.tracks)
            {
                CarveTrackDesc d {};
                d.id = t.id.toRawUTF8();
                d.name = t.name.toRawUTF8();
                d.instrument = spec (t.instrument);
                d.volume_db = t.volumeDb;
                d.pan = t.pan;
                d.mute = t.mute ? 1 : 0;
                d.clips = clips.data() + clips.size();
                d.num_clips = t.clips.size();
                for (const auto& c : t.clips)
                {
                    CarveClip clip {};
                    clip.start = c.start;
                    clip.length = c.length;
                    clip.midi = c.midi.data();
                    clip.num_midi = c.midi.size();
                    clip.midi_bytes = c.bytes.data();
                    clip.num_midi_bytes = c.bytes.size();
                    clips.push_back (clip);
                }
                std::tie (d.effects, d.num_effects) = chain (t.effects);
                d.volume_automation = t.volumeAutomation.data();
                d.num_volume_points = t.volumeAutomation.size();
                d.pan_automation = t.panAutomation.data();
                d.num_pan_points = t.panAutomation.size();
                auto& audio = audioClips.emplace_back();
                for (const auto& c : t.audioClips)
                    audio.push_back ({ c.start, c.length, c.offset, c.file.toRawUTF8() });
                d.audio_clips = audio.data();
                d.num_audio_clips = audio.size();
                d.group = optional (t.group);
                auto& out = sends.emplace_back();
                for (const auto& s : t.sends)
                    out.push_back ({ s.to.toRawUTF8(), s.gainDb });
                d.sends = out.data();
                d.num_sends = out.size();
                tracks.push_back (d);
            }
            for (const auto* busses : { &song.groups, &song.returns })
            {
                auto& out = busses == &song.groups ? groups : returns;
                for (const auto& b : *busses)
                {
                    CarveBusDesc d {};
                    d.id = b.id.toRawUTF8();
                    d.name = b.name.toRawUTF8();
                    d.volume_db = b.volumeDb;
                    d.pan = b.pan;
                    d.mute = b.mute ? 1 : 0;
                    d.pan_law = b.isReturn ? CARVE_PAN_LAW_LINEAR : CARVE_PAN_LAW_SONG;
                    std::tie (d.effects, d.num_effects) = chain (b.effects);
                    out.push_back (d);
                }
            }
            for (const auto& [beat, bpm] : song.tempoChanges)
            {
                tempoChanges.push_back (beat);
                tempoChanges.push_back (bpm);
            }

            desc.bpm = song.bpm;
            desc.sample_rate = song.sampleRate;
            desc.tail = song.tail;
            desc.master_volume_db = song.masterVolumeDb;
            desc.pan_law = song.equalPower ? CARVE_PAN_LAW_EQUAL_POWER : CARVE_PAN_LAW_LINEAR;
            desc.tempo_changes = tempoChanges.data();
            desc.num_tempo_changes = song.tempoChanges.size();
            desc.tracks = tracks.data();
            desc.num_tracks = tracks.size();
            desc.groups = groups.data();
            desc.num_groups = groups.size();
            desc.returns = returns.data();
            desc.num_returns = returns.size();
            std::tie (desc.master_effects, desc.num_master_effects) = chain (song.masterEffects);
        }

        const CarveSongDesc* get() const  { return &desc; }

    private:
        static const char* optional (const juce::String& s)  { return s.isNotEmpty() ? s.toRawUTF8() : nullptr; }

        CarvePluginSpec spec (const CorePluginSpec& s)
        {
            CarvePluginSpec d {};
            d.kind = s.kind;
            d.plugin = optional (s.plugin);
            d.generator = optional (s.generator);
            d.effect = optional (s.effect);
            d.bus = optional (s.bus);
            d.sidechain = optional (s.sidechain);
            if (s.wires)
            {
                auto& wires = numbers.emplace_back();
                for (const auto& [source, dest] : *s.wires)
                {
                    wires.push_back (source);
                    wires.push_back (dest);
                }
                d.has_wires = 1;
                d.wires = wires.data();
                d.num_wires = s.wires->size();
            }
            d.inputs = s.inputs.data();
            d.num_inputs = s.inputs.size();
            auto& curves = automation.emplace_back();
            for (const auto& c : s.automation)
                curves.push_back ({ (std::uint32_t) c.param, c.start, c.end, c.points.data(), c.points.size() });
            d.automation = curves.data();
            d.num_curves = curves.size();
            if (s.tempo)
            {
                auto& steps = pairs.emplace_back();
                for (const auto& [start, bpm] : *s.tempo)
                {
                    steps.push_back (start);
                    steps.push_back (bpm);
                }
                d.has_tempo = 1;
                d.tempo = steps.data();
                d.num_tempo = s.tempo->size();
            }
            d.events = s.events.data();
            d.num_events = s.events.size();
            if (! s.patch.isVoid())
                d.patch_json = patches.emplace_back (juce::JSON::toString (s.patch, true).toStdString()).c_str();
            return d;
        }

        std::pair<const CarvePluginSpec*, size_t> chain (const std::vector<CorePluginSpec>& effects)
        {
            const auto* first = specs.data() + specs.size();
            for (const auto& e : effects)
                specs.push_back (spec (e));
            return { first, effects.size() };
        }

        CarveSongDesc desc {};
        std::vector<CarveTrackDesc> tracks;
        std::vector<CarveBusDesc> groups, returns;
        std::vector<CarveClip> clips;
        std::vector<CarvePluginSpec> specs;
        std::vector<double> tempoChanges;
        // Lists of their own, so that growing one moves nothing pointed into.
        std::deque<std::vector<CarveAudioClip>> audioClips;
        std::deque<std::vector<CarveSend>> sends;
        std::deque<std::vector<std::int32_t>> numbers;
        std::deque<std::vector<double>> pairs;
        std::deque<std::vector<CarveAutomationCurve>> automation;
        std::deque<std::string> patches;
    };
}

CarveSong* makeCarveSong (const CoreSong& song, juce::String& error)
{
    const SongDesc desc (song);
    char err[512] {};
    auto* made = carve_song_new (desc.get(), err, sizeof (err));
    if (made == nullptr)
        error = err;
    return made;
}

} // namespace carve::sync
