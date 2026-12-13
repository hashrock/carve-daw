#include "RustPortsCheck.h"

#include <iostream>
#include <optional>
#include <type_traits>
#include <vector>

#include "plugins/BitcrusherPlugin.h"
#include "plugins/BuiltinEffects.h"
// Tone.
#include "plugins/DistortionPlugin.h"
#include "plugins/OvertopPlugin.h"
#include "plugins/SaturationPlugin.h"
#include "plugins/StereoImagerPlugin.h"
// Time and modulation.
#include "plugins/DelayPlugin.h"
// Dynamics and EQ.
#include "plugins/BusCompressorPlugin.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/LimiterPlugin.h"
#include "plugins/MeteredCompressorPlugin.h"
// Instruments.
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/BassModelPlugin.h"
#include "plugins/ElectricBassPlugin.h"
#include "plugins/PianoPlugin.h"
#include "plugins/SlatePlugin.h"
#include "plugins/presets/FactoryBanks.h"

namespace carve::test
{

#ifdef CARVE_RUST_WAVETABLE

namespace
{
    struct Result
    {
        size_t samples = 0, differing = 0;
        float largest = 0.0f;
        // Blocks after which what the editor reads (K's Shared) differed,
        // and renders whose reported latency did.
        size_t metersDiffer = 0, latencyDiffers = 0;
        // The C++'s loudest sample: an instrument's renders must not be
        // silent, or the two would agree on nothing.
        float peak = 0.0f;
        size_t silentPresets = 0;
    };

    // What one render is: a rate, and how the parameters behave (a preset:
    // one of the type's factory presets, held).
    enum class Moves { defaults, fixed, everyBlock, preset };

    // A factory preset's values in the order of K's table: what it leaves
    // out at its default, as loading it does.
    template <typename K>
    std::array<float, kernels::numParameters<K>> presetValues (const plugins::presets::banks::Preset& preset)
    {
        std::array<float, kernels::numParameters<K>> values {};
        for (size_t i = 0; i < values.size(); ++i)
        {
            values[i] = K::parameters[i].defaultValue;
            for (const auto& setting : preset.settings)
                if (setting.id == juce::Identifier (K::parameters[i].property))
                    values[i] = (float) setting.value;
        }
        return values;
    }

    // A block's notes for an instrument: notes struck and let go (some
    // struck again before let go, some with a note-on of velocity 0), the
    // wheel, the sustain pedal, now and then all notes or all sound off, at
    // times anywhere in the block, both ends included.
    //
    // With `bassMarks`, the Electric Bass's SysEx too (ElectricBassKernel::
    // sysexId): a technique mark beside some note-ons, before or after it,
    // with and without a slide length, some for no note at all; and now and
    // then a slide out of a held note.
    std::vector<juce::MidiMessage> notesFor (juce::Random& random, int numSamples, double sampleRate,
                                             std::vector<int>& held, bool bassMarks = false)
    {
        std::vector<juce::MidiMessage> messages;
        const auto count = random.nextInt (5) == 0 ? random.nextInt (8) : 0;
        for (int i = 0; i < count; ++i)
        {
            const auto r = random.nextInt (40);
            juce::MidiMessage m;
            if (r < 18)
            {
                const auto note = 30 + random.nextInt (70);
                m = juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + random.nextInt (127)));
                held.push_back (note);
            }
            else if (r < 32 && ! held.empty())
            {
                const auto at = (size_t) random.nextInt ((int) held.size());
                m = random.nextInt (4) == 0 ? juce::MidiMessage::noteOn (1, held[at], (juce::uint8) 0)
                                            : juce::MidiMessage::noteOff (1, held[at]);
                held.erase (held.begin() + (long) at);
            }
            else if (r < 35)
                m = juce::MidiMessage::pitchWheel (1, random.nextInt (16384));
            else if (r < 38)
                m = juce::MidiMessage::controllerEvent (1, 64, random.nextInt (128));
            else if (r < 39)
                m = juce::MidiMessage::allNotesOff (1);
            else
                m = juce::MidiMessage::allSoundOff (1);

            const auto where = random.nextInt (6);
            const auto sample = where == 0 ? 0 : where == 1 ? numSamples : random.nextInt (numSamples + 1);
            m.setTimeStamp (sample / sampleRate);

            if (bassMarks && (m.isNoteOn() ? random.nextInt (3) != 0 : random.nextInt (12) == 0))
            {
                const auto* id = plugins::ElectricBassKernel::sysexId;
                const auto note = m.isNoteOn() ? m.getNoteNumber() : 30 + random.nextInt (70);
                const auto ms = random.nextInt (3) == 0 ? 0 : random.nextInt (900);
                juce::MidiMessage mark;

                if (! m.isNoteOn() && ! held.empty() && random.nextBool())
                {
                    // A slide out of a held note: the id, 4, the note, up or
                    // down, the milliseconds.
                    const auto from = held[(size_t) random.nextInt ((int) held.size())];
                    const uint8_t bytes[] = { id[0], id[1], id[2], 4, (uint8_t) from, (uint8_t) random.nextInt (2),
                                              (uint8_t) ((ms >> 14) & 127), (uint8_t) ((ms >> 7) & 127), (uint8_t) (ms & 127) };
                    mark = juce::MidiMessage::createSysExMessage (bytes, (int) sizeof (bytes));
                }
                else if (random.nextBool())
                {
                    const uint8_t bytes[] = { id[0], id[1], id[2], (uint8_t) (1 + random.nextInt (3)), (uint8_t) note,
                                              (uint8_t) ((ms >> 14) & 127), (uint8_t) ((ms >> 7) & 127), (uint8_t) (ms & 127) };
                    mark = juce::MidiMessage::createSysExMessage (bytes, (int) sizeof (bytes));
                }
                else
                {
                    // The older mark, before slides had lengths.
                    const uint8_t bytes[] = { id[0], id[1], id[2], (uint8_t) (1 + random.nextInt (3)), (uint8_t) note };
                    mark = juce::MidiMessage::createSysExMessage (bytes, (int) sizeof (bytes));
                }

                // Mostly beside its note, sometimes a few samples off.
                const auto off = random.nextInt (4) == 0 ? random.nextInt (600) - 300 : 0;
                mark.setTimeStamp (juce::jlimit (0, numSamples, sample + off) / sampleRate);

                if (random.nextBool())
                {
                    messages.push_back (mark);
                    messages.push_back (m);
                }
                else
                {
                    messages.push_back (m);
                    messages.push_back (mark);
                }
                continue;
            }

            messages.push_back (m);
        }

        std::stable_sort (messages.begin(), messages.end(),
                          [] (const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
        return messages;
    }

    template <typename K>
    std::array<float, kernels::numParameters<K>> valuesAt (juce::Random& random, bool atDefaults)
    {
        std::array<float, kernels::numParameters<K>> values {};

        for (size_t i = 0; i < values.size(); ++i)
        {
            const auto& p = K::parameters[i];

            if (atDefaults)
            {
                values[i] = p.defaultValue;
                continue;
            }

            const juce::NormalisableRange<float> range (p.start, p.end, p.interval, p.skew);
            // The ends as often as the middle: that is where clamps and
            // rounding go wrong.
            const auto r = random.nextInt (6);
            const auto proportion = r == 0 ? 0.0f : r == 1 ? 1.0f : random.nextFloat();
            values[i] = range.convertFrom0to1 (proportion);
        }

        return values;
    }

    // A sampler's sounds at random, the same audio for both sides: a few
    // files, mono and stereo, at rates around the render's, cut into
    // excerpts (some empty, some running past the file's end where the
    // song's seconds round so) on key ranges that overlap and leave gaps,
    // with gains and pans past both ends.
    std::unique_ptr<kernels::sampler::SoundSet> randomSounds (juce::Random& random)
    {
        using namespace kernels::sampler;
        std::vector<std::shared_ptr<const AudioData>> files;
        const auto numFiles = 1 + random.nextInt (4);

        for (int f = 0; f < numFiles; ++f)
        {
            auto audio = std::make_shared<AudioData>();
            const double rates[] { 22050.0, 44100.0, 48000.0, 96000.0, 32000.0 };
            audio->sampleRate = rates[random.nextInt (5)];
            const auto length = 1 + random.nextInt (random.nextBool() ? 400 : 60000);
            audio->buffer.setSize (random.nextBool() ? 2 : 1, length);
            const auto hz = 50.0 + 2000.0 * random.nextDouble();
            for (int ch = 0; ch < audio->buffer.getNumChannels(); ++ch)
                for (int i = 0; i < length; ++i)
                    audio->buffer.setSample (ch, i, (float) std::sin (i * hz / audio->sampleRate * (ch + 1))
                                                        * (0.2f + 0.6f * random.nextFloat()));
            files.push_back (audio);
        }

        auto set = std::make_unique<SoundSet>();
        const auto numSounds = random.nextInt (12);

        for (int i = 0; i < numSounds; ++i)
        {
            Sound sound;
            sound.audio = files[(size_t) random.nextInt ((int) files.size())];
            const auto total = sound.audio->buffer.getNumSamples();
            sound.start = random.nextInt (4) == 0 ? 0 : random.nextInt (total + 1);
            sound.length = random.nextInt (6) == 0 ? total - sound.start + random.nextInt (50) : random.nextInt (total - sound.start + 1);
            sound.rootNote = 30 + random.nextInt (70);
            sound.minNote = random.nextInt (4) == 0 ? 0 : 25 + random.nextInt (70);
            sound.maxNote = random.nextInt (4) == 0 ? 127 : sound.minNote + random.nextInt (30);
            sound.gainDb = -30.0f + 36.0f * random.nextFloat();
            sound.pan = -1.3f + 2.6f * random.nextFloat();
            set->push_back (sound);
        }

        return set;
    }

    // What a kernel's Shared is told before a render, the same for both
    // sides, for the kernels whose sound depends on it.
    template <typename K>
    void configure (kernels::SharedType<K>& shared, juce::Random& random, double length,
                    const plugins::presets::banks::Preset* preset)
    {
        if constexpr (std::is_same_v<K, kernels::compressor::Compressor>)
        {
            shared.useSidechain.store (random.nextBool(), std::memory_order_relaxed);
        }
        else if constexpr (std::is_same_v<K, kernels::ducker::Ducker>)
        {
            // Kick notes at a tempo that changes now and then, some closer
            // together than a release, past the end too.
            std::vector<kernels::ducker::Trigger> triggers;
            double t = random.nextDouble() * 0.3, secondsPerBeat = 0.5;

            while (t < length + 1.0)
            {
                if (random.nextInt (8) == 0)
                    secondsPerBeat = 0.25 + random.nextDouble() * 0.5;

                triggers.push_back ({ t, secondsPerBeat });
                t += secondsPerBeat * (random.nextBool() ? 1.0 : 0.25 + random.nextDouble());
            }

            shared.setTriggers (std::move (triggers));
        }
        else if constexpr (std::is_same_v<K, plugins::ElectricBassKernel>)
        {
            // The switches: at random, or as a preset sets them (its amp and
            // fretless; the technique and mono it leaves to the part).
            shared.technique.store (random.nextInt (3), std::memory_order_relaxed);
            shared.mono.store (random.nextInt (4) != 0, std::memory_order_relaxed);
            shared.fretless.store (random.nextBool(), std::memory_order_relaxed);
            shared.ampOn.store (random.nextBool(), std::memory_order_relaxed);

            if (preset != nullptr)
            {
                shared.fretless.store (false, std::memory_order_relaxed);
                shared.ampOn.store (false, std::memory_order_relaxed);
                for (const auto& setting : preset->settings)
                {
                    if (setting.id == juce::Identifier ("fretless"))
                        shared.fretless.store ((bool) setting.value, std::memory_order_relaxed);
                    if (setting.id == juce::Identifier ("ampOn"))
                        shared.ampOn.store ((bool) setting.value, std::memory_order_relaxed);
                }
            }

            juce::ignoreUnused (length);
        }
        else if constexpr (std::is_same_v<K, plugins::AcousticDrumsKernel>)
        {
            // The drums' knobs and the compressor's switch: as a preset sets
            // them (read as a song's state is, clamped), or at random, some at
            // a default and some at the bottom of their travel, where that
            // part of the drum switches off.
            juce::ValueTree tree ("PLUGIN");

            if (preset != nullptr)
            {
                for (const auto& setting : preset->settings)
                    tree.setProperty (setting.id, setting.value, nullptr);
            }
            else
            {
                using P = plugins::AcousticDrumsKernel::Param;

                for (int pad = 0; pad < plugins::AcousticDrumsKernel::numPads; ++pad)
                    for (int p = 0; p < plugins::AcousticDrumsKernel::numParams; ++p)
                    {
                        const auto& spec = plugins::AcousticDrumsKernel::getParamSpec ((P) p);
                        const auto r = random.nextInt (8);
                        const auto v = r < 3   ? spec.defaultValue
                                       : r < 4 ? spec.minimum
                                               : spec.minimum + random.nextFloat() * (spec.maximum - spec.minimum);
                        tree.setProperty (plugins::AcousticDrumsPlugin::getPropertyId (pad, (P) p), v, nullptr);
                    }

                tree.setProperty ("compOn", random.nextBool(), nullptr);
            }

            plugins::AcousticDrumsPlugin::readValues (tree, shared);
            juce::ignoreUnused (length);
        }
        else if constexpr (std::is_same_v<K, kernels::sampler::Sampler>)
        {
            shared.publish (randomSounds (random));
            juce::ignoreUnused (length, preset);
        }
        else
        {
            juce::ignoreUnused (shared, random, length, preset);
        }
    }

    // The same input, blocks, parameters, transport and Shared through K
    // (the C++) and kernels::RustPort<K>; how they differ. The Compressor,
    // whose plugin has a sidechain input, gets a third channel with one in
    // (bursts, like a kick), as the app hands it; the rest get the pair.
    template <typename K>
    Result compare (double sampleRate, Moves moves, int seed,
                    const plugins::presets::banks::Preset* preset = nullptr)
    {
        using Port = kernels::RustPort<K>;

        constexpr int maxBlock = 512;
        constexpr int length = 48000;

        constexpr int numChannels = std::is_same_v<K, kernels::compressor::Compressor> ? 3 : 2;

        juce::Random random (seed);
        std::vector<float> input[3];

        for (auto& channel : input)
            channel.resize ((size_t) length);

        // A swept sine with noise on it, past full scale now and then.
        double phase = 0.0;
        for (int i = 0; i < length; ++i)
        {
            const auto hz = 40.0 * std::pow (400.0, (double) i / length);
            phase += juce::MathConstants<double>::twoPi * hz / sampleRate;
            const auto level = 0.3f + 1.0f * (float) ((i / 4000) % 3) * 0.5f;
            input[0][(size_t) i] = level * (float) std::sin (phase) + 0.1f * (random.nextFloat() - 0.5f);
            input[1][(size_t) i] = level * (float) std::cos (phase * 1.01) + 0.1f * (random.nextFloat() - 0.5f);

            const auto sinceBurst = i % 11025;
            input[2][(size_t) i] = sinceBurst < 2000 ? (float) (std::sin (sinceBurst * 0.02) * (1.0 - sinceBurst / 2000.0)) : 0.0f;
        }

        std::vector<float> cpp[numChannels], rust[numChannels];
        for (int ch = 0; ch < numChannels; ++ch)
            cpp[ch] = rust[ch] = input[ch];

        auto values = moves == Moves::preset && preset != nullptr ? presetValues<K> (*preset)
                                                                  : valuesAt<K> (random, moves == Moves::defaults);
        Result result;
        std::vector<int> held;

        // A kernel with a Shared plays into one each, which are compared
        // too: it is what the editor reads.
        kernels::SharedType<K> originalShared, portShared;
        std::optional<K> original;
        std::optional<Port> port;

        const auto configSeed = random.nextInt();
        juce::Random configA (configSeed), configB (configSeed);
        configure<K> (originalShared, configA, length / sampleRate, preset);
        configure<K> (portShared, configB, length / sampleRate, preset);

        if constexpr (kernels::hasShared<K>)
        {
            original.emplace (originalShared);
            port.emplace (portShared);
        }
        else
        {
            original.emplace();
            port.emplace();
        }

        const kernels::ProcessSpec spec { sampleRate, maxBlock, values };
        original->prepare (spec);
        port->prepare (spec);

        if constexpr (requires { original->latencySamples(); })
            if (! juce::exactlyEqual (original->latencySamples(), port->latencySamples()))
                ++result.latencyDiffers;

        std::array<float, 0> noMeters {};
        auto metersOf = [&noMeters] (auto& shared)
        {
            if constexpr (requires { K::meterValues (shared); })
                return K::meterValues (shared);
            else
                return noMeters;
        };

        // Stopped for a while now and then, from a place in the song.
        double time = random.nextDouble() * 2.0;
        bool playing = random.nextInt (4) != 0;

        for (int start = 0; start < length;)
        {
            const auto n = juce::jmin (length - start, 1 + random.nextInt (maxBlock));

            if (moves == Moves::everyBlock)
                values = valuesAt<K> (random, false);

            // A kernel that follows the tempo gets one that moves too.
            const auto bpm = K::info.readsTempo && moves == Moves::everyBlock ? 40.0 + 200.0 * random.nextDouble()
                                                                               : 97.0;

            if (random.nextInt (16) == 0)
                playing = ! playing;

            float* a[numChannels], * b[numChannels];
            for (int ch = 0; ch < numChannels; ++ch)
            {
                a[ch] = cpp[ch].data() + start;
                b[ch] = rust[ch].data() + start;
            }

            kernels::ProcessBlock block;
            block.numChannels = numChannels;
            block.numSamples = n;
            block.parameters = values;
            block.bpm = bpm;
            block.playing = playing;
            block.time = time;

            // The kit plays its cheaper real-time quality but in a render.
            if constexpr (std::is_same_v<K, plugins::AcousticDrumsKernel>)
                block.rendering = random.nextBool();

            // Now and then the sampler is handed a new set while notes play,
            // the same to both: one, or two before a block (the second
            // replacing the first, never taken), or none at all.
            if constexpr (std::is_same_v<K, kernels::sampler::Sampler>)
                if (random.nextInt (24) == 0)
                {
                    const auto setSeed = random.nextInt();
                    const auto times = 1 + random.nextInt (2);
                    for (int t = 0; t < times; ++t)
                    {
                        juce::Random forOriginal (setSeed + t), forPort (setSeed + t);
                        const auto none = random.nextInt (8) == 0;
                        originalShared.publish (none ? nullptr : randomSounds (forOriginal));
                        portShared.publish (none ? nullptr : randomSounds (forPort));
                    }
                }

            // An instrument gets notes; the same for both.
            std::vector<juce::MidiMessage> messages;
            std::vector<const juce::MidiMessage*> pointers;
            if constexpr (K::info.takesMidi)
            {
                messages = notesFor (random, n, sampleRate, held,
                                     std::is_same_v<K, plugins::ElectricBassKernel>);
                for (const auto& m : messages)
                    pointers.push_back (&m);
                block.midi = kernels::MidiView (pointers.data(), pointers.size());
                block.allNotesOff = random.nextInt (60) == 0;
                if (block.allNotesOff)
                    held.clear();
            }

            block.channels = a;
            original->process (block);
            block.channels = b;
            port->process (block);

            const auto x = metersOf (originalShared), y = metersOf (portShared);
            for (size_t m = 0; m < x.size(); ++m)
                if (! juce::exactlyEqual (x[m], y[m]))
                    ++result.metersDiffer;

            if (playing)
                time += n / sampleRate;

            start += n;
        }

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto& x = cpp[ch];
            const auto& y = rust[ch];

            for (size_t i = 0; i < x.size(); ++i)
            {
                ++result.samples;
                result.peak = juce::jmax (result.peak, std::abs (x[i]));
                if (! juce::exactlyEqual (x[i], y[i]))
                {
                    ++result.differing;
                    result.largest = juce::jmax (result.largest, std::abs (x[i] - y[i]));
                }
            }
        }

        return result;
    }

    template <typename Port>
    bool check()
    {
        using K = typename Port::Original;
        Result total;
        int seed = 1;

        for (const auto rate : { 44100.0, 48000.0, 96000.0 })
            for (const auto moves : { Moves::defaults, Moves::fixed, Moves::fixed, Moves::everyBlock, Moves::everyBlock })
            {
                const auto r = compare<K> (rate, moves, seed++);
                total.samples += r.samples;
                total.differing += r.differing;
                total.largest = juce::jmax (total.largest, r.largest);
                total.metersDiffer += r.metersDiffer;
                total.latencyDiffers += r.latencyDiffers;
                total.peak = juce::jmax (total.peak, r.peak);
            }

        // An instrument plays each of its factory presets too.
        if constexpr (K::info.takesMidi)
            for (const auto& bank : { plugins::presets::banks::slate(), plugins::presets::banks::electricBass(),
                                       plugins::presets::banks::piano(), plugins::presets::banks::bassModel(),
                                       plugins::presets::banks::acousticDrums() })
                if (juce::String (bank.pluginType) == K::info.xmlTypeName)
                    for (const auto& preset : bank.presets)
                        for (const auto rate : { 44100.0, 48000.0 })
                        {
                            const auto r = compare<K> (rate, Moves::preset, seed++, &preset);
                            total.samples += r.samples;
                            total.differing += r.differing;
                            total.largest = juce::jmax (total.largest, r.largest);
                            if (r.peak <= 0.0f)
                                ++total.silentPresets;
                        }

        const auto silent = K::info.takesMidi && (total.peak <= 0.0f || total.silentPresets > 0);
        const auto same = total.differing == 0 && total.metersDiffer == 0 && total.latencyDiffers == 0 && ! silent;
        std::cout << (same ? "  same    " : "  DIFFER  ") << K::info.xmlTypeName << ": "
                  << total.samples << " samples";

        if (! same)
            std::cout << ", " << total.differing << " differ, by up to "
                      << juce::Decibels::gainToDecibels (total.largest, -400.0f) << " dBFS";

        if (total.metersDiffer > 0)
            std::cout << ", the editor's meters differ after " << total.metersDiffer << " blocks";

        if (total.latencyDiffers > 0)
            std::cout << ", the latency differs";

        if constexpr (K::info.takesMidi)
        {
            std::cout << ", peak " << juce::Decibels::gainToDecibels (total.peak, -400.0f) << " dBFS";
            if (total.silentPresets > 0)
                std::cout << ", " << total.silentPresets << " preset renders SILENT";
        }

        std::cout << "\n";
        return same;
    }
} // namespace

int runRustPortChecks()
{
    std::cout << "The C++ kernels and their carve-core ports, through the same input and moves:\n";

    int failed = 0;
    // A port adds its line here.
    failed += check<plugins::BitcrusherKernel>() ? 0 : 1;
    failed += check<plugins::FilterKernel>() ? 0 : 1;
    // Tone.
    failed += check<plugins::DistortionKernel>() ? 0 : 1;
    failed += check<plugins::SaturationKernel>() ? 0 : 1;
    failed += check<plugins::OvertopKernel>() ? 0 : 1;
    failed += check<plugins::StereoImagerKernel>() ? 0 : 1;
    // Time and modulation.
    failed += check<plugins::DelayKernel>() ? 0 : 1;
    failed += check<plugins::ChorusKernel>() ? 0 : 1;
    failed += check<plugins::PhaserKernel>() ? 0 : 1;
    failed += check<plugins::ReverbKernel>() ? 0 : 1;
    // Dynamics and EQ.
    failed += check<plugins::CompressorKernel>() ? 0 : 1;
    failed += check<plugins::BusCompressorKernel>() ? 0 : 1;
    failed += check<plugins::LimiterKernel>() ? 0 : 1;
    failed += check<plugins::EqualiserKernel>() ? 0 : 1;
    failed += check<plugins::DuckerKernel>() ? 0 : 1;
    // Instruments.
    failed += check<plugins::SlateKernel>() ? 0 : 1;
    failed += check<plugins::ElectricBassPortKernel>() ? 0 : 1;
    failed += check<plugins::PianoPortKernel>() ? 0 : 1;
    failed += check<plugins::BassModelPortKernel>() ? 0 : 1;
    failed += check<plugins::AcousticDrumsPortKernel>() ? 0 : 1;
    failed += check<plugins::SamplerPortKernel>() ? 0 : 1;

    std::cout << "\n" << failed << " ported type" << (failed == 1 ? "" : "s") << " differ\n";
    return failed;
}

#else

int runRustPortChecks()
{
    std::cout << "This build has no carve-core (CARVE_RUST_WAVETABLE is off): nothing to compare.\n";
    return 0;
}

#endif

} // namespace carve::test
