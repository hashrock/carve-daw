#include "RustPortsCheck.h"

#include <algorithm>
#include <utility>
#include <span>
#include <cstdint>
#include <cstddef>
#include <bit>
#include <array>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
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
#include "plugins/PitchShifterPlugin.h"
// Dynamics and EQ.
#include "plugins/BusCompressorPlugin.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/LimiterPlugin.h"
#include "plugins/MeteredCompressorPlugin.h"
#include "plugins/MultibandCompressorPlugin.h"
#include "plugins/MultibandLimiterPlugin.h"
// Instruments.
#include "plugins/AcousticDrumsPlugin.h"
#include "plugins/BreakPlugin.h"
#include "plugins/DrumSynthPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/SamplerPlugin.h"
#include "plugins/BassModelPlugin.h"
#include "plugins/ElectricBassPlugin.h"
#include "plugins/PianoPlugin.h"
#include "plugins/SlatePlugin.h"
#include "plugins/SfzPlugin.h"
#include "plugins/SoundFontPlugin.h"
#include "plugins/UtauPlugin.h"
#include "plugins/InstrumentData.h"
#include "plugins/VocalModelPlugin.h"
#include "voice/VocalScore.h"
#include "voice/Voicebank.h"
#include "voice/VoiceSynth.h"
#include "plugins/presets/FactoryBanks.h"

#include <carve_gabber.h>
#include <carve_engine.h>
#include <carve_vocal.h>

namespace carve::test
{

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
    //
    // With `controllers`, the SF2 player's too, in place of some of the
    // pedal: volume, expression and pan (both halves), the RPNs for bend
    // range and tuning with their data, reset all, and the bank selects it
    // leaves out.
    std::vector<juce::MidiMessage> notesFor (juce::Random& random, int numSamples, double sampleRate,
                                             std::vector<int>& held, bool bassMarks = false, bool controllers = false)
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
            else if (r < 38 && controllers && random.nextBool())
            {
                const int ccs[] { 7, 39, 11, 43, 10, 42, 6, 38, 100, 101, 98, 99, 121, 0, 32, 1, 64 };
                const auto cc = ccs[random.nextInt ((int) std::size (ccs))];
                // RPN 0 to 2 most of the time, so the data lands somewhere.
                const auto value = (cc == 100 || cc == 101) && random.nextInt (4) != 0 ? (cc == 101 ? 0 : random.nextInt (3))
                                                                                        : random.nextInt (128);
                m = juce::MidiMessage::controllerEvent (1, cc, value);
            }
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

            // One that starts below its range (an SFZ player's controller)
            // is left there more often than not: there it does another thing.
            if (p.defaultValue < p.start && random.nextInt (4) != 0)
                values[i] = p.defaultValue;
        }

        return values;
    }

    // A sampler's sounds at random, the same audio for both sides: a few
    // files, mono and stereo, at rates around the render's, cut into
    // excerpts (some empty, some running past the file's end where the
    // song's seconds round so) on key ranges that overlap and leave gaps,
    // with gains and pans past both ends.
    // An SFZ instrument made at random, as text the real parser reads, over
    // a few random samples: key and velocity layers, keyswitches (on keys
    // the test's notes reach), round robins, random draws, release
    // triggers, first and legato triggers, choke groups, loops, envelopes,
    // controller ranges and pitch offsets; some samples missing, some
    // regions silences, some loops to the sample's last frame.
    std::shared_ptr<const kernels::sfz::Source> randomSfzSource (juce::Random& random, std::uint64_t serial)
    {
        using namespace kernels::sfz;
        auto pick = [&random] (std::initializer_list<const char*> options)
        {
            return juce::String (options.begin()[random.nextInt ((int) options.size())]);
        };

        juce::String text;
        const auto switches = random.nextBool();
        if (switches)
            text << "<global> sw_lokey=30 sw_hikey=34" << (random.nextBool() ? " sw_default=32" : "") << "\n";
        if (random.nextBool())
            text << "<control> set_cc1=" << random.nextInt (128) << " set_cc74=" << 127.0f * random.nextFloat() << "\n";
        text << "<curve> curve_index=9 v000=" << random.nextFloat() - 0.5f << " v064=" << random.nextFloat() << " v127=1\n";

        const auto numSamples = 1 + random.nextInt (4);
        const auto numRegions = random.nextInt (24);
        for (int i = 0; i < numRegions; ++i)
        {
            text << (random.nextInt (4) == 0 ? "<group> " : "") << "<region> sample="
                 << (random.nextInt (8) == 0 ? juce::String ("*silence") : "s" + juce::String (random.nextInt (numSamples + 1)) + ".wav");
            const auto lo = 30 + random.nextInt (70);
            text << " lokey=" << lo << " hikey=" << juce::jmin (127, lo + random.nextInt (30));
            if (random.nextBool())
                text << " pitch_keycenter=" << 30 + random.nextInt (70);
            if (random.nextInt (3) == 0)
            {
                const auto v = 1 + random.nextInt (127);
                text << " lovel=" << v << " hivel=" << juce::jmin (127, v + random.nextInt (80));
            }
            if (switches && random.nextBool())
                text << " sw_last=" << 30 + random.nextInt (5);
            if (random.nextInt (5) == 0)
                text << " sw_down=" << 30 + random.nextInt (70);
            if (random.nextInt (8) == 0)
                text << " sw_up=" << 30 + random.nextInt (70);
            if (random.nextInt (8) == 0)
                text << " sw_previous=" << 30 + random.nextInt (70);
            if (random.nextInt (3) == 0)
            {
                const auto length = 2 + random.nextInt (3);
                text << " seq_length=" << length << " seq_position=" << 1 + random.nextInt (length);
            }
            if (random.nextInt (4) == 0)
            {
                const auto a = random.nextFloat();
                text << " lorand=" << a << " hirand=" << juce::jmin (1.0f, a + random.nextFloat());
            }
            if (random.nextInt (4) == 0)
                text << " trigger=" << pick ({ "release", "first", "legato", "attack" });
            if (random.nextInt (4) == 0)
                text << " group=" << 1 + random.nextInt (3) << " off_by=" << 1 + random.nextInt (3)
                     << (random.nextBool() ? " off_mode=normal" : "");
            if (random.nextInt (3) == 0)
                text << " loop_mode=" << pick ({ "loop_continuous", "loop_sustain", "one_shot", "no_loop" })
                     << " loop_start=" << random.nextInt (2000) << " loop_end=" << random.nextInt (30000);
            if (random.nextInt (4) == 0)
                text << " offset=" << random.nextInt (3000);
            if (random.nextInt (4) == 0)
                text << " end=" << random.nextInt (40000);
            if (random.nextInt (2) == 0)
                text << " ampeg_attack=" << random.nextFloat() * 0.05f << " ampeg_decay=" << random.nextFloat() * 0.3f
                     << " ampeg_sustain=" << random.nextFloat() * 100.0f << " ampeg_release=" << random.nextFloat() * 0.4f;
            if (random.nextInt (4) == 0)
                text << " ampeg_delay=" << random.nextFloat() * 0.01f << " ampeg_hold=" << random.nextFloat() * 0.05f;
            if (random.nextInt (3) == 0)
                text << " locc1=" << random.nextInt (64) << " hicc1=" << 64 + random.nextInt (64);
            if (random.nextInt (4) == 0)
                text << " locc64=" << random.nextInt (128);
            if (random.nextBool())
                text << " volume=" << -20.0f + 26.0f * random.nextFloat() << " pan=" << -130.0f + 260.0f * random.nextFloat();
            if (random.nextInt (3) == 0)
                text << " amp_veltrack=" << -120.0f + 240.0f * random.nextFloat() << " amplitude=" << 120.0f * random.nextFloat();
            if (random.nextInt (3) == 0)
                text << " tune=" << random.nextInt (200) - 100 << " transpose=" << random.nextInt (25) - 12
                     << " pitch_keytrack=" << random.nextInt (200) - 50;
            if (random.nextInt (4) == 0)
                text << " bend_up=" << random.nextInt (1200) << " bend_down=" << -random.nextInt (1200);
            if (random.nextInt (3) == 0)
                text << " amp_velcurve_" << 1 + random.nextInt (127) << "=" << random.nextFloat()
                     << " amp_velcurve_" << random.nextInt (128) << "=" << random.nextFloat();
            if (random.nextInt (3) == 0)
                text << " width=" << -120.0f + 240.0f * random.nextFloat();
            // On controllers the test's messages send, and on ones only the
            // parameters move.
            for (int m = random.nextInt (4); --m >= 0;)
            {
                static constexpr std::pair<const char*, float> targets[] {
                    { "tune", 2400.0f }, { "volume", 24.0f }, { "amplitude", 120.0f }, { "pan", 200.0f }, { "width", 200.0f },
                    { "ampeg_delay", 0.02f }, { "ampeg_attack", 0.1f }, { "ampeg_hold", 0.1f }, { "ampeg_decay", 0.3f },
                    { "ampeg_sustain", 100.0f }, { "ampeg_release", 0.3f },
                };
                const auto& [target, most] = targets[random.nextInt ((int) std::size (targets))];
                const auto cc = juce::String (pick ({ "1", "64", "74", "7", "105" }));
                text << " " << target << "_oncc" << cc << "=" << most * (random.nextFloat() * 1.4f - 0.4f)
                     << " " << target << "_curvecc" << cc << "=" << random.nextInt (11);
            }
            text << "\n";
        }

        auto instrument = std::make_shared<Instrument> (parse (text));

        std::vector<std::shared_ptr<const kernels::sampler::AudioData>> files;
        for (int f = 0; f < numSamples; ++f)
        {
            if (random.nextInt (6) == 0)
            {
                files.push_back (nullptr);
                continue;
            }
            auto audio = std::make_shared<kernels::sampler::AudioData>();
            const double rates[] { 22050.0, 44100.0, 48000.0, 96000.0 };
            audio->sampleRate = rates[random.nextInt (4)];
            const auto length = 1 + random.nextInt (random.nextBool() ? 400 : 40000);
            audio->buffer.setSize (random.nextBool() ? 2 : 1, length);
            const auto hz = 50.0 + 2000.0 * random.nextDouble();
            for (int ch = 0; ch < audio->buffer.getNumChannels(); ++ch)
                for (int i = 0; i < length; ++i)
                    audio->buffer.setSample (ch, i, (float) std::sin (i * hz / audio->sampleRate * (ch + 1))
                                                        * (0.2f + 0.6f * random.nextFloat()));
            files.push_back (audio);
        }

        auto source = std::make_shared<Source>();
        source->serial = serial;
        source->instrument = instrument;
        for (auto& region : instrument->regions)
        {
            const auto index = region.sample.fromFirstOccurrenceOf ("s", false, false).getIntValue();
            source->audio.push_back (! region.isSilence() && index < (int) files.size() ? files[(size_t) index] : nullptr);

            if (const auto& audio = source->audio.back(); audio != nullptr && region.loopEnd >= 0 && random.nextBool())
            {
                region.loopEnd = audio->buffer.getNumSamples() - 1;
                region.loopStart = juce::jmin (region.loopStart, juce::jmax ((juce::int64) 0, region.loopEnd - 40));
                region.end = random.nextBool() ? -1 : region.loopEnd;
            }
        }
        source->index();
        return source;
    }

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

    // A break slicer's loop at random, the same audio for both sides: two
    // channels (a mono file reads into both) at a rate around the render's,
    // cut in order at frames that may repeat or sit at either end, sometimes
    // no cuts at all or no audio (a file that did not load), played as
    // recorded or repitched to a tempo.
    std::shared_ptr<const kernels::breakslicer::Program> randomLoop (juce::Random& random)
    {
        using namespace kernels::breakslicer;
        auto program = std::make_shared<Program>();

        if (random.nextInt (10) != 0)
        {
            auto audio = std::make_shared<Audio>();
            const double rates[] { 22050.0, 44100.0, 48000.0, 96000.0, 32000.0 };
            audio->sampleRate = rates[random.nextInt (5)];
            const auto length = 2 + random.nextInt (random.nextBool() ? 600 : 60000);
            audio->buffer.setSize (2, length);
            const auto hz = 50.0 + 2000.0 * random.nextDouble();
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < length; ++i)
                    audio->buffer.setSample (ch, i, (float) std::sin (i * hz / audio->sampleRate * (ch + 1))
                                                        * (0.2f + 0.6f * random.nextFloat()));
            program->audio = audio;

            const auto numCuts = random.nextInt (6) == 0 ? 0 : 1 + random.nextInt (24);
            for (int c = 0; c < numCuts; ++c)
                program->sliceStartFrames.push_back (random.nextInt (5) == 0 ? (c == 0 ? 0.0 : length)
                                                                             : random.nextDouble() * length);
            std::sort (program->sliceStartFrames.begin(), program->sliceStartFrames.end());
        }

        program->rate = random.nextBool() ? 1.0 : 0.125 + 7.875 * random.nextDouble();
        return program;
    }

    // A block's notes for the break slicer: slices struck and let go (some
    // past the last cut, some with velocity 0), now and then all notes or all
    // sound off; and its play-mode triggers (BreakSlicer::sysexId) beside
    // some note-ons, before or after them, a few samples off or for no note
    // at all: every mode (3, gone since, included), with and without a
    // length, tuned, a buzz with its pitch and starting rate, and some of the
    // wrong size.
    std::vector<juce::MidiMessage> breakNotesFor (juce::Random& random, int numSamples, double sampleRate,
                                                  std::vector<int>& held)
    {
        using Slicer = kernels::breakslicer::BreakSlicer;
        std::vector<juce::MidiMessage> messages;
        const auto count = random.nextInt (4) == 0 ? random.nextInt (8) : 0;

        for (int i = 0; i < count; ++i)
        {
            const auto r = random.nextInt (40);
            juce::MidiMessage m;
            if (r < 20)
            {
                const auto note = Slicer::firstNote - 2 + random.nextInt (30);
                m = juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + random.nextInt (127)));
                held.push_back (note);
            }
            else if (r < 36 && ! held.empty())
            {
                const auto at = (size_t) random.nextInt ((int) held.size());
                m = random.nextInt (4) == 0 ? juce::MidiMessage::noteOn (1, held[at], (juce::uint8) 0)
                                            : juce::MidiMessage::noteOff (1, held[at]);
                held.erase (held.begin() + (long) at);
            }
            else if (r < 38)
                m = juce::MidiMessage::allNotesOff (1);
            else if (r < 39)
                m = juce::MidiMessage::allSoundOff (1);
            else
                m = juce::MidiMessage::pitchWheel (1, random.nextInt (16384));

            const auto where = random.nextInt (6);
            const auto sample = where == 0 ? 0 : where == 1 ? numSamples : random.nextInt (numSamples + 1);
            m.setTimeStamp (sample / sampleRate);

            if (m.isNoteOn() ? random.nextInt (3) != 0 : random.nextInt (16) == 0)
            {
                const auto note = m.isNoteOn() ? m.getNoteNumber() : Slicer::firstNote + random.nextInt (24);
                const auto mode = random.nextInt (7);
                const auto ms = random.nextInt (4) == 0 ? 0 : random.nextInt (1200);
                const auto tune = random.nextInt (3) == 0 ? 64 : random.nextInt (128);
                std::vector<uint8_t> bytes { Slicer::sysexId[0], Slicer::sysexId[1], Slicer::sysexId[2],
                                             (uint8_t) mode, (uint8_t) note,
                                             (uint8_t) ((ms >> 14) & 127), (uint8_t) ((ms >> 7) & 127), (uint8_t) (ms & 127),
                                             (uint8_t) tune };
                // A buzz's pitch and starting rate (tenths of a hertz), some
                // with no ramp; now and then a trigger of the wrong size.
                if (mode == 6 ? random.nextInt (8) != 0 : random.nextInt (16) == 0)
                {
                    const auto from = random.nextInt (4) == 0 ? 0 : random.nextInt (30000);
                    bytes.insert (bytes.end(), { (uint8_t) random.nextInt (128), (uint8_t) ((from >> 14) & 127),
                                                 (uint8_t) ((from >> 7) & 127), (uint8_t) (from & 127) });
                }
                if (random.nextInt (24) == 0)
                    bytes.pop_back();

                auto trigger = juce::MidiMessage::createSysExMessage (bytes.data(), (int) bytes.size());
                const auto off = random.nextInt (4) == 0 ? random.nextInt (1600) - 800 : 0;
                trigger.setTimeStamp (juce::jlimit (0, numSamples, sample + off) / sampleRate);

                if (random.nextBool())
                {
                    messages.push_back (trigger);
                    messages.push_back (m);
                }
                else
                {
                    messages.push_back (m);
                    messages.push_back (trigger);
                }
                continue;
            }

            messages.push_back (m);
        }

        std::stable_sort (messages.begin(), messages.end(),
                          [] (const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
        return messages;
    }

    // An SF2 file's bytes, for fonts made at random: samples as shorts (the
    // format's 46 zeros after them added here), each preset with an
    // instrument of its own whose zones list their generators in order (the
    // sample id, 53, last), and a global zone of preset generators.
    struct Sf2Spec
    {
        struct Sample { std::uint32_t start, end, loopStart, loopEnd, rate; std::uint8_t root; std::int8_t correction; };
        struct Preset
        {
            juce::String name;
            std::uint16_t bank = 0, program = 0;
            std::vector<std::pair<std::uint16_t, std::int16_t>> global;
            std::vector<std::vector<std::pair<std::uint16_t, std::int16_t>>> zones;
        };
        std::vector<std::int16_t> samples;
        std::vector<Sample> headers;
        std::vector<Preset> presets;
    };

    juce::MemoryBlock writeSf2 (const Sf2Spec& spec)
    {
        juce::MemoryOutputStream out;
        auto u16 = [] (juce::MemoryOutputStream& o, int v) { o.writeShort ((short) v); };
        auto u32 = [] (juce::MemoryOutputStream& o, std::uint32_t v) { o.writeInt ((int) v); };
        auto name = [] (juce::MemoryOutputStream& o, const juce::String& n)
        {
            char bytes[20] {};
            n.copyToUTF8 (bytes, 20);
            bytes[19] = 0;
            o.write (bytes, 20);
        };
        auto chunk = [&] (juce::MemoryOutputStream& o, const char* id, const juce::MemoryBlock& body)
        {
            o.write (id, 4);
            u32 (o, (std::uint32_t) body.getSize());
            o.write (body.getData(), body.getSize());
        };

        juce::MemoryOutputStream phdr, pbag, pgen, inst, ibag, igen, shdr, smpl;
        int pgens = 0, ibags = 0, igens = 0, pbags = 0;
        for (size_t p = 0; p < spec.presets.size(); ++p)
        {
            const auto& preset = spec.presets[p];
            name (phdr, preset.name);
            u16 (phdr, preset.program);
            u16 (phdr, preset.bank);
            u16 (phdr, pbags);
            u32 (phdr, 0); u32 (phdr, 0); u32 (phdr, 0);

            if (! preset.global.empty())
            {
                u16 (pbag, pgens); u16 (pbag, 0); ++pbags;
                for (auto [oper, amount] : preset.global) { u16 (pgen, oper); u16 (pgen, amount); ++pgens; }
            }
            u16 (pbag, pgens); u16 (pbag, 0); ++pbags;
            u16 (pgen, 41); u16 (pgen, (int) p); ++pgens;

            name (inst, preset.name);
            u16 (inst, ibags);
            for (const auto& zone : preset.zones)
            {
                u16 (ibag, igens); u16 (ibag, 0); ++ibags;
                for (auto [oper, amount] : zone) { u16 (igen, oper); u16 (igen, amount); ++igens; }
            }
        }
        name (phdr, "EOP"); u16 (phdr, 0); u16 (phdr, 0); u16 (phdr, pbags); u32 (phdr, 0); u32 (phdr, 0); u32 (phdr, 0);
        u16 (pbag, pgens); u16 (pbag, 0);
        u16 (pgen, 0); u16 (pgen, 0);
        name (inst, "EOI"); u16 (inst, ibags);
        u16 (ibag, igens); u16 (ibag, 0);
        u16 (igen, 0); u16 (igen, 0);

        for (const auto& h : spec.headers)
        {
            name (shdr, "s");
            u32 (shdr, h.start); u32 (shdr, h.end); u32 (shdr, h.loopStart); u32 (shdr, h.loopEnd); u32 (shdr, h.rate);
            shdr.writeByte ((char) h.root); shdr.writeByte ((char) h.correction);
            u16 (shdr, 0); u16 (shdr, 1);
        }
        name (shdr, "EOS");
        for (int i = 0; i < 26; ++i) shdr.writeByte (0);

        for (auto v : spec.samples) u16 (smpl, v);
        for (int i = 0; i < 46; ++i) u16 (smpl, 0);

        auto list = [&] (const char* kind, std::initializer_list<std::pair<const char*, const juce::MemoryOutputStream*>> chunks)
        {
            juce::MemoryOutputStream body;
            body.write (kind, 4);
            for (auto [id, c] : chunks)
                chunk (body, id, c->getMemoryBlock());
            return body.getMemoryBlock();
        };

        juce::MemoryOutputStream ifil, pmod, imod;
        u16 (ifil, 2); u16 (ifil, 1);
        for (int i = 0; i < 10; ++i) { pmod.writeByte (0); imod.writeByte (0); }

        juce::MemoryOutputStream riff;
        riff.write ("sfbk", 4);
        chunk (riff, "LIST", list ("INFO", { { "ifil", &ifil } }));
        chunk (riff, "LIST", list ("sdta", { { "smpl", &smpl } }));
        chunk (riff, "LIST", list ("pdta", { { "phdr", &phdr }, { "pbag", &pbag }, { "pmod", &pmod }, { "pgen", &pgen },
                                             { "inst", &inst }, { "ibag", &ibag }, { "imod", &imod }, { "igen", &igen },
                                             { "shdr", &shdr } }));
        chunk (out, "RIFF", riff.getMemoryBlock());
        return out.getMemoryBlock();
    }

    // A font at random: a few waveforms, looped or not, and presets whose
    // zones reach every generator TinySoundFont plays -- key and velocity
    // ranges, envelopes (keyed hold and decay too), the filter and both
    // LFOs to pitch, filter and volume, tuning, pan, exclusive classes --
    // inside the ranges a well-made font keeps to (sample offsets that stay
    // inside the sample: TinySoundFont trusts them).
    Sf2Spec randomFont (juce::Random& random)
    {
        Sf2Spec spec;
        const auto numSamples = 1 + random.nextInt (3);
        for (int s = 0; s < numSamples; ++s)
        {
            const auto start = (std::uint32_t) spec.samples.size();
            const auto length = 200 + random.nextInt (random.nextBool() ? 2000 : 30000);
            const auto period = 20.0 + 200.0 * random.nextDouble();
            const auto noise = random.nextFloat() * 0.3f;
            for (int i = 0; i < length; ++i)
            {
                const auto v = std::sin (i * juce::MathConstants<double>::twoPi / period) * 0.7
                               + (random.nextFloat() - 0.5f) * noise;
                spec.samples.push_back ((std::int16_t) juce::jlimit (-32768.0, 32767.0, v * 32767.0));
            }
            for (int i = 0; i < 46; ++i)
                spec.samples.push_back (0);
            const auto loopStart = start + (std::uint32_t) random.nextInt (length / 2);
            const auto loopEnd = loopStart + 8 + (std::uint32_t) random.nextInt (length / 2 - 8);
            const std::uint32_t rates[] { 22050, 44100, 48000, 32000 };
            spec.headers.push_back ({ start, start + (std::uint32_t) length, loopStart, loopEnd, rates[random.nextInt (4)],
                                      (std::uint8_t) (40 + random.nextInt (50)), (std::int8_t) (random.nextInt (21) - 10) });
        }

        auto amount = [&random] (int lo, int hi) { return (std::int16_t) (lo + random.nextInt (hi - lo + 1)); };
        auto range = [&random] () { const auto lo = random.nextInt (90); return (std::int16_t) (lo | ((lo + 20 + random.nextInt (60)) << 8)); };
        auto someGens = [&] (bool forPreset)
        {
            std::vector<std::pair<std::uint16_t, std::int16_t>> gens;
            if (random.nextInt (3) == 0) gens.push_back ({ 43, range() });
            if (random.nextInt (4) == 0) gens.push_back ({ 44, (std::int16_t) (random.nextInt (60) | ((60 + random.nextInt (68)) << 8)) });
            const auto count = random.nextInt (forPreset ? 4 : 14);
            for (int g = 0; g < count; ++g)
            {
                switch (random.nextInt (forPreset ? 8 : 22))
                {
                    case 0:  gens.push_back ({ 48, amount (0, 300) }); break;
                    case 1:  gens.push_back ({ 17, amount (-500, 500) }); break;
                    case 2:  gens.push_back ({ 8, amount (-3000, 3000) }); break;
                    case 3:  gens.push_back ({ 51, amount (-12, 12) }); break;
                    case 4:  gens.push_back ({ 52, amount (-50, 50) }); break;
                    case 5:  gens.push_back ({ (std::uint16_t) (33 + random.nextInt (6)), amount (-3000, 1000) }); break;
                    case 6:  gens.push_back ({ 5, amount (-200, 200) }); break;
                    case 7:  gens.push_back ({ 9, amount (0, 200) }); break;
                    case 8:  gens.push_back ({ 8, amount (1500, 14000) }); break;
                    case 9:  gens.push_back ({ 9, amount (0, 960) }); break;
                    case 10: gens.push_back ({ (std::uint16_t) (5 + random.nextInt (3)), amount (-1200, 1200) }); break;
                    case 11: gens.push_back ({ (std::uint16_t) (10 + random.nextInt (2)), amount (-6000, 6000) }); break;
                    case 12: gens.push_back ({ 13, amount (-200, 200) }); break;
                    case 13: gens.push_back ({ (std::uint16_t) (21 + 2 * random.nextInt (2)), amount (-12000, 0) }); break;
                    case 14: gens.push_back ({ (std::uint16_t) (22 + 2 * random.nextInt (2)), amount (-3000, 1500) }); break;
                    case 15: gens.push_back ({ (std::uint16_t) (25 + random.nextInt (6)), amount (-12000, 1000) }); break;
                    case 16: gens.push_back ({ 29, amount (0, 1000) }); break;
                    case 17: gens.push_back ({ 37, amount (0, 1440) }); break;
                    case 18: gens.push_back ({ (std::uint16_t) (31 + 8 * random.nextInt (2) + random.nextInt (2)), amount (-100, 100) }); break;
                    case 19: gens.push_back ({ 56, amount (0, 200) }); break;
                    case 20: gens.push_back ({ 57, amount (0, 2) }); break;
                    default: gens.push_back ({ 58, amount (36, 84) }); break;
                }
            }
            return gens;
        };

        const auto numPresets = 1 + random.nextInt (4);
        for (int p = 0; p < numPresets; ++p)
        {
            Sf2Spec::Preset preset;
            preset.name = "Preset " + juce::String (p);
            const std::uint16_t banks[] { 0, 0, 1, 128 };
            preset.bank = banks[random.nextInt (4)];
            preset.program = (std::uint16_t) random.nextInt (8);
            if (random.nextInt (3) == 0)
                preset.global = someGens (true);

            const auto numZones = 1 + random.nextInt (4);
            // An instrument global zone now and then: generators, no sample.
            if (random.nextInt (3) == 0)
                preset.zones.push_back (someGens (false));
            for (int z = 0; z < numZones; ++z)
            {
                auto zone = someGens (false);
                const auto sample = random.nextInt (numSamples);
                const auto length = (int) (spec.headers[(size_t) sample].end - spec.headers[(size_t) sample].start);
                const int modes[] { 0, 1, 1, 3 };
                zone.push_back ({ 54, (std::int16_t) modes[random.nextInt (4)] });
                if (random.nextInt (4) == 0) zone.push_back ({ 0, amount (0, juce::jmin (length / 4, 2000)) });
                if (random.nextInt (4) == 0) zone.push_back ({ 1, amount (-juce::jmin (length / 4, 2000), 0) });
                if (random.nextInt (6) == 0) zone.push_back ({ 2, amount (0, 4) });
                if (random.nextInt (6) == 0) zone.push_back ({ 3, amount (-4, 0) });
                zone.push_back ({ 53, (std::int16_t) sample });
                preset.zones.push_back (std::move (zone));
            }
            spec.presets.push_back (std::move (preset));
        }
        return spec;
    }

    // The fonts the SF2 player is checked with: TinySoundFont's example
    // (a real piano, its loops and envelopes as a font maker set them) and
    // some made at random, as both sides read them (TinySoundFont, here
    // through the kernel's Font) and the bytes, for carve-core's reader.
    struct TestFont
    {
        std::shared_ptr<plugins::soundfont::Font> font;
        juce::MemoryBlock bytes;
        juce::String name;
    };

    const std::vector<TestFont>& testFonts()
    {
        static const auto fonts = []
        {
            std::vector<TestFont> made;
            const juce::File example (CARVE_TEST_SOUNDFONT);
            juce::MemoryBlock bytes;
            if (example.loadFileAsData (bytes))
                if (auto font = plugins::soundfont::Font::load (example))
                    made.push_back ({ font, bytes, "the example font" });

            juce::Random random (20261213);
            for (int i = 0; i < 6; ++i)
            {
                const auto file = juce::File::createTempFile (".sf2");
                const auto written = writeSf2 (randomFont (random));
                if (file.replaceWithData (written.getData(), written.getSize()))
                    if (auto font = plugins::soundfont::Font::load (file))
                        made.push_back ({ font, written, "random font " + juce::String (i + 1) });
                file.deleteFile();
            }
            return made;
        }();
        return fonts;
    }

    // A source for the SF2 player: one of the fonts and one of its presets,
    // now and then a preset it lacks (which the player passes over) or no
    // font at all.
    std::shared_ptr<const plugins::soundfont::Source> soundFontSource (juce::Random& random, std::uint64_t serial)
    {
        const auto& fonts = testFonts();
        if (fonts.empty() || random.nextInt (12) == 0)
            return plugins::soundfont::makeSource (nullptr, 0, 0, 44100.0, serial);

        const auto& font = fonts[(size_t) random.nextInt ((int) fonts.size())].font;
        const auto& preset = font->presets[(size_t) random.nextInt ((int) font->presets.size())];
        auto bank = preset.bank, program = preset.program;
        if (random.nextInt (10) == 0)
        {
            bank = random.nextInt (3) == 0 ? 7 : 0;
            program = random.nextInt (128);
        }
        // The rate is the synth's until a kernel sets its own (both do).
        return plugins::soundfont::makeSource (font, bank, program, 44100.0, serial);
    }

    // carve-core's SF2 reader against TinySoundFont's, on each test font:
    // the same presets in the same order, the same regions to the bit, the
    // same samples.
    bool checkSf2Reader()
    {
        struct PresetHead
        {
            char name[20];
            std::uint16_t preset, bank;
            const void* regions;
            int regionNum;
        };
        constexpr size_t regionSize = 168;

        int differ = 0;
        for (const auto& test : testFonts())
        {
            auto* read = carve_sf2_parse (static_cast<const unsigned char*> (test.bytes.getData()), test.bytes.getSize());
            const auto mine = carve_sf2_view (read);
            const auto& theirs = test.font->view;
            bool same = read != nullptr && mine.preset_count == theirs.presetCount && mine.sample_count == theirs.sampleCount
                        && std::memcmp (mine.samples, theirs.samples, theirs.sampleCount * sizeof (float)) == 0;

            for (int p = 0; same && p < theirs.presetCount; ++p)
            {
                const auto& a = static_cast<const PresetHead*> (theirs.presets)[p];
                const auto& b = static_cast<const PresetHead*> (mine.presets)[p];
                same = std::memcmp (a.name, b.name, sizeof (a.name)) == 0 && a.preset == b.preset && a.bank == b.bank
                       && a.regionNum == b.regionNum
                       && std::memcmp (a.regions, b.regions, (size_t) a.regionNum * regionSize) == 0;
            }

            if (! same)
            {
                std::cout << "  DIFFER  SF2 reader: " << test.name << "\n";
                ++differ;
            }
            carve_sf2_free (read);
        }

        if (differ == 0)
            std::cout << "  same    SF2 reader: " << testFonts().size() << " fonts\n";
        return differ == 0;
    }

    // A Kick Designer patch at random: a factory preset now and then, else
    // every number anywhere around its clamps (the ends as often as the
    // middle), up to four stages of every shape, some switched off, some
    // with their curves dragged about (out of order, past the edges, fewer
    // points, one or none).
    plugins::gabber::Patch randomKickPatch (juce::Random& r)
    {
        namespace gabber = plugins::gabber;
        if (r.nextInt (4) == 0)
            return gabber::getFactoryPreset (r.nextInt (gabber::numFactoryPresets));

        auto pick = [&r] (double lo, double hi)
        {
            const auto k = r.nextInt (8);
            return k == 0 ? lo : k == 1 ? hi : lo + (hi - lo) * r.nextDouble();
        };

        gabber::Patch p;
        p.base = pick (15.0, 130.0);
        p.sweep = pick (-20.0, 750.0);
        p.pitchDecay = pick (0.0, 0.12);
        p.attack = pick (-0.001, 0.012);
        p.duration = pick (0.1, 1.4);
        p.click = pick (-0.1, 1.1);
        p.noise = pick (-0.1, 1.1);
        p.gain = pick (-30.0, 15.0);
        p.normalize = r.nextInt (4) != 0;
        p.stages.clear();

        for (int i = 0, count = r.nextInt (5); i < count; ++i)
        {
            auto stage = gabber::makeStage ((gabber::Shape) r.nextInt (gabber::numShapes));
            stage.enabled = r.nextInt (6) != 0;
            stage.startFreq = pick (10.0, 20000.0);
            stage.endFreq = pick (10.0, 20000.0);
            stage.startGain = pick (-30.0, 30.0);
            stage.endGain = pick (-30.0, 30.0);
            stage.q = pick (0.1, 12.0);
            stage.drive = pick (-15.0, 40.0);
            stage.mix = pick (-0.1, 1.1);
            stage.output = pick (-30.0, 15.0);

            if (r.nextBool())
            {
                for (auto& point : stage.points)
                {
                    point.x += (r.nextDouble() - 0.5) * 0.2;
                    point.y = pick (-1.3, 1.3);
                }
                if (r.nextInt (4) == 0)
                    stage.points.resize ((size_t) r.nextInt ((int) stage.points.size()));
            }

            p.stages.push_back (stage);
        }

        return p;
    }

    // The kick a random patch renders to, by the C++ (gabber::render), at a
    // rate the render may or may not play at (a kick at another rate plays
    // resampled): what the kernels are handed.
    std::shared_ptr<const plugins::GabberKickKernel::RenderedKick> randomKick (juce::Random& r, std::uint64_t revision)
    {
        static constexpr double rates[] { 44100.0, 48000.0, 96000.0, 22050.0 };
        const auto rate = rates[r.nextInt ((int) std::size (rates))];
        auto result = plugins::gabber::render (randomKickPatch (r), rate);

        auto kick = std::make_shared<plugins::GabberKickKernel::RenderedKick>();
        kick->samples = std::move (result.samples);
        kick->sampleRate = rate;
        kick->peak = result.peak;
        kick->limited = result.limited;
        kick->revision = revision;
        return kick;
    }

    // What a kernel's Shared is told before a render, the same for both
    // sides, for the kernels whose sound depends on it.
    template <typename K>
    void configure (kernels::SharedType<K>& shared, juce::Random& random, double length,
                    const plugins::presets::banks::Preset* preset)
    {
        // What a preview's picture listens to, as well as the whole sound.
        if constexpr (requires { shared.listenTo.store (0); })
            shared.listenTo.store (random.nextBool() ? 0 : random.nextInt (2 * K::previewBands + 1), std::memory_order_relaxed);

        if constexpr (requires { shared.useSidechain.store (true); })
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
        else if constexpr (std::is_same_v<K, plugins::soundfont::SoundFontKernel>)
        {
            shared.source.publish (soundFontSource (random, 1));
            juce::ignoreUnused (length, preset);
        }
        else if constexpr (std::is_same_v<K, kernels::sfz::SfzKernel>)
        {
            shared.source.publish (randomSfzSource (random, 1));
            juce::ignoreUnused (length, preset);
        }
        else if constexpr (std::is_same_v<K, kernels::breakslicer::BreakSlicer>)
        {
            shared.program.publish (randomLoop (random));
            juce::ignoreUnused (length, preset);
        }
        else if constexpr (std::is_same_v<K, plugins::GabberKickKernel>)
        {
            // Now and then nothing yet: a note then plays nothing.
            if (random.nextInt (10) != 0)
                shared.kicks.publish (randomKick (random, 1));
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

        constexpr int numChannels = requires (kernels::SharedType<K>& s) { s.useSidechain.store (true); } ? 3 : 2;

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
        std::uint64_t soundFontSerial = 1;
        juce::ignoreUnused (soundFontSerial);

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

        // The drum machines are prepared again part way, as playing from
        // another place in the song does, and start there with every note
        // stopped and a hit on the first sample.
        constexpr bool startsAgain = std::is_same_v<K, plugins::DrumSynthKernel> || std::is_same_v<K, plugins::GabberKickKernel>;
        const auto startAgainAt = startsAgain && random.nextBool() ? length / 4 + random.nextInt (length / 2) : length;
        bool startedAgain = false;
        std::uint64_t kickRevision = 1;
        juce::ignoreUnused (kickRevision);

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

            // Now and then the SF2 player is handed a new source while notes
            // play, the same to both: mostly another preset of the same font
            // (a program change), sometimes another font or none, sometimes
            // two before a block.
            if constexpr (std::is_same_v<K, plugins::soundfont::SoundFontKernel>)
                if (random.nextInt (20) == 0)
                {
                    const auto times = 1 + random.nextInt (2);
                    for (int t = 0; t < times; ++t)
                    {
                        ++soundFontSerial;
                        const auto current = originalShared.source.get();
                        const auto sameFont = current != nullptr && current->font != nullptr && random.nextInt (4) != 0;
                        const auto setSeed = random.nextInt();
                        juce::Random forOriginal (setSeed), forPort (setSeed);
                        if (sameFont)
                        {
                            const auto& presets = current->font->presets;
                            const auto& p = presets[(size_t) forOriginal.nextInt ((int) presets.size())];
                            originalShared.source.publish (
                                plugins::soundfont::makeSource (current->font, p.bank, p.program, 44100.0, soundFontSerial));
                            portShared.source.publish (
                                plugins::soundfont::makeSource (current->font, p.bank, p.program, 44100.0, soundFontSerial));
                        }
                        else
                        {
                            originalShared.source.publish (soundFontSource (forOriginal, soundFontSerial));
                            portShared.source.publish (soundFontSource (forPort, soundFontSerial));
                        }
                    }
                }

            // Now and then the SFZ player is handed another instrument while
            // notes play, the same to both, sometimes two before a block.
            if constexpr (std::is_same_v<K, kernels::sfz::SfzKernel>)
                if (random.nextInt (30) == 0)
                    for (int t = 0, times = 1 + random.nextInt (2); t < times; ++t)
                    {
                        ++soundFontSerial;
                        const auto setSeed = random.nextInt();
                        juce::Random forOriginal (setSeed), forPort (setSeed);
                        originalShared.source.publish (randomSfzSource (forOriginal, soundFontSerial));
                        portShared.source.publish (randomSfzSource (forPort, soundFontSerial));
                    }

            // Now and then the break slicer is handed another loop while
            // slices play, the same to both: new cuts or another speed of
            // the same audio (voices keep playing), other audio, or none.
            if constexpr (std::is_same_v<K, kernels::breakslicer::BreakSlicer>)
                if (random.nextInt (24) == 0)
                {
                    const auto setSeed = random.nextInt();
                    juce::Random forOriginal (setSeed), forPort (setSeed);
                    const auto choice = random.nextInt (8);
                    auto next = [&] (kernels::breakslicer::BreakSlicer::Shared& shared, juce::Random& r)
                    {
                        if (choice == 0)
                            return std::shared_ptr<const kernels::breakslicer::Program> {};
                        const auto current = shared.program.get();
                        auto made = randomLoop (r);
                        if (choice < 5 && current != nullptr && current->audio != nullptr)
                        {
                            auto same = std::make_shared<kernels::breakslicer::Program> (*made);
                            same->audio = current->audio;
                            same->sliceStartFrames.clear();
                            const auto frames = current->audio->buffer.getNumSamples();
                            for (int c = 0, cuts = 1 + r.nextInt (16); c < cuts; ++c)
                                same->sliceStartFrames.push_back (r.nextDouble() * frames);
                            std::sort (same->sliceStartFrames.begin(), same->sliceStartFrames.end());
                            return std::shared_ptr<const kernels::breakslicer::Program> (same);
                        }
                        return made;
                    };
                    originalShared.program.publish (next (originalShared, forOriginal));
                    portShared.program.publish (next (portShared, forPort));
                }

            // Now and then the Kick Designer is handed a new kick while one
            // plays, the same to both (the hit sounding plays on from its
            // own), or the same kick again.
            if constexpr (std::is_same_v<K, plugins::GabberKickKernel>)
                if (random.nextInt (30) == 0)
                {
                    const auto kick = random.nextInt (5) == 0 && originalShared.kicks.get() != nullptr
                                          ? originalShared.kicks.get()
                                          : randomKick (random, ++kickRevision);
                    originalShared.kicks.publish (kick);
                    portShared.kicks.publish (kick);
                }

            bool startingAgain = false;
            if constexpr (startsAgain)
                if (! startedAgain && start >= startAgainAt)
                {
                    startedAgain = startingAgain = true;
                    original->prepare (spec);
                    port->prepare (spec);
                }

            // An instrument gets notes; the same for both.
            std::vector<juce::MidiMessage> messages;
            std::vector<const juce::MidiMessage*> pointers;
            if constexpr (K::info.takesMidi)
            {
                if constexpr (std::is_same_v<K, kernels::breakslicer::BreakSlicer>)
                    messages = breakNotesFor (random, n, sampleRate, held);
                else
                    messages = notesFor (random, n, sampleRate, held,
                                         std::is_same_v<K, plugins::ElectricBassKernel>,
                                         std::is_same_v<K, plugins::soundfont::SoundFontKernel>
                                             || std::is_same_v<K, kernels::sfz::SfzKernel>);

                // Mostly the keys a drum is on (the rest are silent), and
                // the kick's root note half the time (the rest repitch it).
                if constexpr (std::is_same_v<K, plugins::DrumSynthKernel>)
                {
                    static constexpr int drumNotes[] { 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 56, 57 };
                    for (auto& m : messages)
                        if (m.isNoteOnOrOff() && random.nextInt (5) != 0)
                            m.setNoteNumber (drumNotes[random.nextInt ((int) std::size (drumNotes))]);
                }
                else if constexpr (std::is_same_v<K, plugins::GabberKickKernel>)
                {
                    for (auto& m : messages)
                        if (m.isNoteOnOrOff() && random.nextBool())
                            m.setNoteNumber (plugins::GabberKickKernel::rootNote);
                }

                block.allNotesOff = random.nextInt (60) == 0;

                if (startingAgain)
                {
                    const auto note = std::is_same_v<K, plugins::GabberKickKernel> ? 36 : 36 + random.nextInt (8);
                    auto hit = juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + random.nextInt (127)));
                    hit.setTimeStamp (0.0);
                    messages.insert (messages.begin(), hit);
                    block.allNotesOff = true;
                }

                for (const auto& m : messages)
                    pointers.push_back (&m);
                block.midi = kernels::MidiView (pointers.data(), pointers.size());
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
                                       plugins::presets::banks::acousticDrums(), plugins::presets::banks::drumSynth() })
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

    // The Modelled Voice, three ways: the C++ kernel singing with the C++
    // voice, the C++ kernel with carve-core's voice (what the host's path
    // plays), and carve-core's own kernel (vocal_model/kernel.rs, what it
    // plays natively: live keys planned in Rust, the plans and the live
    // lyric read through Shared::nativeTable as bind hands it over). The
    // first result holds the second against the first, the other the third.
    // Each render sings a phrase of random kana through triggers placed
    // where the sync puts them (some again later with a skip, as a seek
    // does), live keys on a live lyric between them (Japanese or English,
    // replaced part way), all notes off now and then, with the knobs held,
    // moved every block, or a factory preset.
    std::pair<Result, Result> compareVocal (double sampleRate, Moves moves, int seed, const plugins::presets::banks::Preset* preset)
    {
        using K = plugins::VocalModelKernel;
        namespace vocal = voice::vocal;

        juce::Random random (seed);
        const int length = (int) (sampleRate * 7.0);
        constexpr int maxBlock = 512;

        auto values = moves == Moves::preset && preset != nullptr ? presetValues<K> (*preset)
                                                                  : valuesAt<K> (random, moves == Moves::defaults);

        // The phrase, planned as VocalModelSinger plans a part: per note its
        // events relative to the note, the trigger as far ahead as the first.
        static const char* const kana[] = { "あ", "い", "う", "え", "お", "か", "さ", "た", "な", "は", "ま", "や", "ら",
                                            "わ", "ん", "きゃ", "しゅ", "ちょ", "が", "ざ", "だ", "ば", "ぱ", "っ", "ー",
                                            "ふ", "つ", "じ", "にゃ", "りょ", "ka", "su", "" };
        std::vector<vocal::PartNote> notes;
        double at = 0.2 + random.nextDouble() * 0.3;
        for (int i = 0, count = 3 + random.nextInt (10); i < count && at < length / sampleRate - 1.0; ++i)
        {
            vocal::PartNote note;
            note.start = at;
            note.length = 0.12 + random.nextDouble() * 0.7;
            note.midi = 50 + random.nextInt (25);
            note.velocity = 40 + random.nextInt (88);
            note.lyric = kana[random.nextInt ((int) std::size (kana))];
            if (random.nextInt (4) == 0)
                note.lyric += kana[random.nextInt ((int) std::size (kana))];
            notes.push_back (note);
            at += note.length + (random.nextInt (3) == 0 ? 0.05 + random.nextDouble() * 0.5 : 0.0);
        }

        const auto center = vocal::centerFor (values[K::fold]);
        const auto planned = vocal::planPart (notes, center, values[K::strength], values[K::speed]);

        std::vector<std::unique_ptr<K::Plan>> plans;
        K::Shared original, port;
        struct Trigger
        {
            int sample, id;
            double skip;
        };
        std::vector<Trigger> triggers;

        for (size_t i = 0; i < notes.size(); ++i)
        {
            if (planned[i].empty())
                continue;

            auto plan = std::make_unique<K::Plan>();
            plan->events = planned[i];
            double earliest = 0.0;
            for (auto& e : plan->events)
            {
                e.t -= notes[i].start;
                earliest = std::min (earliest, e.t);
            }
            plan->leadSec = -earliest;
            plan->seal();

            const auto id = (int) plans.size();
            original.table[(size_t) id].store (plan.get());
            port.table[(size_t) id].store (plan.get());

            const auto triggerAt = notes[i].start - plan->leadSec;
            triggers.push_back ({ juce::jmax (0, (int) std::lround (triggerAt * sampleRate)), id, 0.0 });

            // A seek into the note: the same plan again, its start skipped.
            if (random.nextInt (5) == 0)
            {
                const auto skip = random.nextDouble() * (plan->leadSec + notes[i].length);
                triggers.push_back ({ juce::jmax (0, (int) std::lround ((triggerAt + skip + 0.5) * sampleRate)), id, skip });
            }

            plans.push_back (std::move (plan));
        }

        std::stable_sort (triggers.begin(), triggers.end(), [] (const Trigger& a, const Trigger& b) { return a.sample < b.sample; });

        // The live lyric, the same for all three, replaced part way.
        static const char* const lyrics[] = { "さくらさいた", "きゃっと", "", "ふじさんっー", "twinkle little star",
                                              "strengths of the world", "ah" };
        auto pickLyric = [&random]
        {
            const auto* text = lyrics[random.nextInt ((int) std::size (lyrics))];
            return std::string (text).find_first_of ("abcdefghijklmnopqrstuvwxyz") != std::string::npos
                       ? vocal::parseEnglish (text) : vocal::parseLyrics (text);
        };
        const auto live = pickLyric();
        const auto liveLater = pickLyric();
        const auto relyricAt = random.nextInt (length);
        for (auto* shared : { &original, &port })
            shared->setLiveLyric (live, 0.0);

        K cpp (original, plugins::VocalModelEngine::Backend::cpp);
        K rust (port, plugins::VocalModelEngine::Backend::rust);
        const kernels::ProcessSpec spec { sampleRate, maxBlock, values };
        cpp.prepare (spec);
        rust.prepare (spec);

        // carve-core's kernel, bound to the port's Shared as native.rs binds it.
        K::Shared nativeShared;
        for (size_t i = 0; i < plans.size(); ++i)
            nativeShared.table[i].store (plans[i].get());
        nativeShared.setLiveLyric (live, 0.0);
        auto* native = carve_fx_new (K::info.xmlTypeName);
        carve_fx_bind_plans (native, reinterpret_cast<const CarvePlanTable*> (&nativeShared.nativeTable));
        carve_fx_prepare_with (native, sampleRate, maxBlock, values.data(), values.size());

        std::vector<float> outCpp[2], outRust[2], outNative[2];
        for (int ch = 0; ch < 2; ++ch)
        {
            outCpp[ch].assign ((size_t) length, 0.0f);
            outRust[ch].assign ((size_t) length, 0.0f);
            outNative[ch].assign ((size_t) length, 0.0f);
        }

        Result result, nativeResult;
        std::vector<int> held;
        size_t nextTrigger = 0;
        const auto numChannels = random.nextInt (5) == 0 ? 1 : 2;

        for (int start = 0; start < length;)
        {
            const auto n = juce::jmin (length - start, 1 + random.nextInt (maxBlock));

            if (moves == Moves::everyBlock && random.nextInt (8) == 0)
                values = valuesAt<K> (random, false);

            if (start <= relyricAt && relyricAt < start + n)
                for (auto* shared : { &original, &port, &nativeShared })
                    shared->setLiveLyric (liveLater, 0.0);

            std::vector<juce::MidiMessage> messages;
            while (nextTrigger < triggers.size() && triggers[nextTrigger].sample < start + n)
            {
                const auto& t = triggers[nextTrigger++];
                auto m = K::createTrigger (t.id, t.skip);
                m.setTimeStamp (juce::jmax (0, t.sample - start) / sampleRate);
                messages.push_back (m);
            }

            // Live keys now and then.
            if (random.nextInt (40) == 0)
            {
                auto m = held.empty() || random.nextBool() ? juce::MidiMessage::noteOn (1, 50 + random.nextInt (24), (juce::uint8) 100)
                                                           : juce::MidiMessage::noteOff (1, held.back());
                if (m.isNoteOn())
                    held.push_back (m.getNoteNumber());
                else
                    held.pop_back();
                m.setTimeStamp (random.nextInt (n + 1) / sampleRate);
                messages.push_back (m);
            }

            if (random.nextInt (300) == 0)
            {
                auto m = random.nextBool() ? juce::MidiMessage::allNotesOff (1) : juce::MidiMessage::allSoundOff (1);
                m.setTimeStamp (random.nextInt (n + 1) / sampleRate);
                messages.push_back (m);
                held.clear();
            }

            std::stable_sort (messages.begin(), messages.end(),
                              [] (const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
            std::vector<const juce::MidiMessage*> pointers;
            for (const auto& m : messages)
                pointers.push_back (&m);

            float* a[2] = { outCpp[0].data() + start, outCpp[1].data() + start };
            float* b[2] = { outRust[0].data() + start, outRust[1].data() + start };

            kernels::ProcessBlock block;
            block.numChannels = numChannels;
            block.numSamples = n;
            block.parameters = values;
            block.midi = kernels::MidiView (pointers.data(), pointers.size());
            block.allNotesOff = random.nextInt (500) == 0;

            block.channels = a;
            cpp.process (block);
            block.channels = b;
            rust.process (block);

            std::vector<CarveFxMidi> midi;
            for (const auto& m : messages)
            {
                CarveFxMidi out {};
                out.time = m.getTimeStamp();
                out.size = (unsigned int) m.getRawDataSize();
                std::copy_n (m.getRawData(), std::min ((int) std::size (out.data), m.getRawDataSize()), out.data);
                midi.push_back (out);
            }
            float* c[2] = { outNative[0].data() + start, outNative[1].data() + start };
            const CarveFxBlock nativeBlock {
                .params = values.data(), .num_params = values.size(),
                .channels = c, .num_channels = numChannels, .num_samples = n,
                .playing = false, .time = 0.0, .bpm = 120.0,
                .inputs = nullptr, .num_inputs = 0, .events = nullptr, .num_events = 0,
                .midi = midi.data(), .num_midi = midi.size(), .all_notes_off = block.allNotesOff,
                .rendering = false,
            };
            carve_fx_process_block (native, &nativeBlock);

            if (! juce::exactlyEqual (original.sungHz.load(), port.sungHz.load())
                || original.voiced.load() != port.voiced.load())
                ++result.metersDiffer;

            K::Shared fromNative;
            std::array<float, K::numMeters> meters {};
            K::publishMeters (fromNative, std::span<const float> (meters.data(), carve_fx_meters (native, meters.data(), meters.size())));
            if (! juce::exactlyEqual (original.sungHz.load(), fromNative.sungHz.load())
                || original.voiced.load() != fromNative.voiced.load())
                ++nativeResult.metersDiffer;

            start += n;
        }
        carve_fx_free (native);

        for (int ch = 0; ch < numChannels; ++ch)
            for (size_t i = 0; i < (size_t) length; ++i)
            {
                ++result.samples;
                result.peak = juce::jmax (result.peak, std::abs (outCpp[ch][i]));
                if (! juce::exactlyEqual (outCpp[ch][i], outRust[ch][i]))
                {
                    ++result.differing;
                    result.largest = juce::jmax (result.largest, std::abs (outCpp[ch][i] - outRust[ch][i]));
                }
                ++nativeResult.samples;
                nativeResult.peak = result.peak;
                if (! juce::exactlyEqual (outCpp[ch][i], outNative[ch][i]))
                {
                    ++nativeResult.differing;
                    nativeResult.largest = juce::jmax (nativeResult.largest, std::abs (outCpp[ch][i] - outNative[ch][i]));
                }
            }

        return { result, nativeResult };
    }

    // How the Pitch Shifter's one knob moves through a render.
    enum class ShiftMoves { none, held, everyBlock, ramp, steps };

    // The Pitch Shifter: its stretcher keeps state over blocks of 120 ms
    // (and quiets down to a plain copy after a while of silence), so a render
    // here is long, with silence and near-silence in it, and is prepared
    // again part way (as a new rate or a reset does) with another largest
    // block. Mono, stereo and three channels; blocks of any length, some
    // longer than the largest prepared for (the kernel splits them).
    Result comparePitchShifter (double sampleRate, int numChannels, ShiftMoves moves, int seed)
    {
        using K = kernels::pitchshifter::PitchShifter;
        using Port = kernels::RustPort<K>;

        juce::Random random (seed);
        const int length = (int) (sampleRate * 2.5);
        int maxBlock = 64 + random.nextInt (1024);

        // Tones that glide, noise, a stretch of silence long enough for the
        // stretcher to give up on (past two blocks), then one quiet enough
        // to count as silence, then sound again.
        std::vector<std::vector<float>> cpp ((size_t) numChannels, std::vector<float> ((size_t) length)), rust;
        double phase = 0.0;
        const auto silenceFrom = (int) (sampleRate * (0.8 + 0.3 * random.nextDouble()));
        const auto silenceTo = silenceFrom + (int) (sampleRate * 0.5);
        for (int i = 0; i < length; ++i)
        {
            phase += juce::MathConstants<double>::twoPi * (110.0 + 600.0 * i / length) / sampleRate;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto v = 0.4f * (float) std::sin (phase * (ch + 1)) + 0.2f * (float) std::sin (phase * 3.01)
                       + 0.05f * (random.nextFloat() - 0.5f);
                if (i >= silenceFrom && i < silenceTo)
                    v = i < silenceFrom + (silenceTo - silenceFrom) / 2 ? 0.0f : v * 1.0e-9f;
                cpp[(size_t) ch][(size_t) i] = v;
            }
        }
        rust = cpp;

        auto knob = [&random]
        {
            const auto r = random.nextInt (6);
            return r == 0 ? 0.0f : r == 1 ? (float) (random.nextInt (49) - 24) : r == 2 ? (random.nextBool() ? -24.0f : 24.0f)
                                                                                         : -24.0f + 48.0f * random.nextFloat();
        };
        std::array<float, 1> values { moves == ShiftMoves::none ? 0.0f : knob() };
        const auto rampTo = knob();

        Result result;
        K original;
        Port port;
        kernels::ProcessSpec spec { sampleRate, maxBlock, values };
        original.prepare (spec);
        port.prepare (spec);
        auto latencyOf = [&] { return ! juce::exactlyEqual (original.latencySamples(), port.latencySamples()) ? 1 : 0; };
        result.latencyDiffers += (size_t) latencyOf();

        const auto prepareAgainAt = random.nextBool() ? (int) (length * (0.3 + 0.5 * random.nextDouble())) : length;
        bool preparedAgain = false;

        for (int start = 0; start < length;)
        {
            const auto n = juce::jmin (length - start, random.nextInt (8) == 0 ? maxBlock + random.nextInt (2 * maxBlock)
                                                                               : 1 + random.nextInt (maxBlock));

            if (moves == ShiftMoves::everyBlock)
                values[0] = knob();
            else if (moves == ShiftMoves::ramp)
                values[0] = values[0] + (rampTo - values[0]) * 0.01f;
            else if (moves == ShiftMoves::steps && random.nextInt (40) == 0)
                values[0] = knob();

            if (! preparedAgain && start >= prepareAgainAt)
            {
                preparedAgain = true;
                maxBlock = 64 + random.nextInt (1024);
                spec = { sampleRate, maxBlock, values };
                original.prepare (spec);
                port.prepare (spec);
                result.latencyDiffers += (size_t) latencyOf();
            }

            std::vector<float*> a, b;
            for (int ch = 0; ch < numChannels; ++ch)
            {
                a.push_back (cpp[(size_t) ch].data() + start);
                b.push_back (rust[(size_t) ch].data() + start);
            }

            kernels::ProcessBlock block;
            block.numChannels = numChannels;
            block.numSamples = n;
            block.parameters = values;
            block.channels = a.data();
            original.process (block);
            block.channels = b.data();
            port.process (block);
            start += n;
        }

        for (int ch = 0; ch < numChannels; ++ch)
            for (size_t i = 0; i < (size_t) length; ++i)
            {
                const auto x = cpp[(size_t) ch][i], y = rust[(size_t) ch][i];
                ++result.samples;
                result.peak = juce::jmax (result.peak, std::abs (x));
                if (! juce::exactlyEqual (x, y))
                {
                    ++result.differing;
                    result.largest = juce::jmax (result.largest, std::abs (x - y));
                }
            }

        return result;
    }

    bool checkPitchShifter()
    {
        Result total;
        int seed = 1;
        int renders = 0;

        // The rates cover each FFT shape the stretcher picks: a power of 2
        // times 3 (most), times 1 (32 kHz) and times 5 (40 kHz).
        for (const auto rate : { 44100.0, 48000.0, 96000.0, 22050.0, 32000.0, 40000.0 })
            for (const auto channels : { 1, 2, 3 })
                for (const auto moves : { ShiftMoves::none, ShiftMoves::held, ShiftMoves::everyBlock, ShiftMoves::ramp,
                                          ShiftMoves::steps })
                {
                    const auto r = comparePitchShifter (rate, channels, moves, seed++);
                    ++renders;
                    total.samples += r.samples;
                    total.differing += r.differing;
                    total.largest = juce::jmax (total.largest, r.largest);
                    total.latencyDiffers += r.latencyDiffers;
                    total.peak = juce::jmax (total.peak, r.peak);
                }

        const auto same = total.differing == 0 && total.latencyDiffers == 0 && total.peak > 0.0f;
        std::cout << (same ? "  same    " : "  DIFFER  ") << kernels::pitchshifter::PitchShifter::info.xmlTypeName << ": "
                  << total.samples << " samples in " << renders << " renders";
        if (total.differing > 0)
            std::cout << ", " << total.differing << " differ, by up to "
                      << juce::Decibels::gainToDecibels (total.largest, -400.0f) << " dBFS";
        if (total.latencyDiffers > 0)
            std::cout << ", the latency differs";
        std::cout << ", peak " << juce::Decibels::gainToDecibels (total.peak, -400.0f) << " dBFS\n";
        return same;
    }

    // The live keys' planning, which the native kernel does in Rust
    // (carve-core/src/instruments/vocal_model/score.rs): planNote,
    // planRelease (both forms), leadTime and pressureFor against
    // VocalScore.cpp's, event for event and to the bit, with the state each
    // leaves. Moras read from kana, from English words (clusters, codas,
    // diphthongs, weak syllables) and made up field by field; notes alone
    // and in chains (as live keys and a part's notes are planned), with and
    // without the notes around them, held or not, at any speed, with an
    // expression or the live one; states carried over or made up.
    bool checkVocalPlanners()
    {
        namespace vocal = voice::vocal;
        static_assert (sizeof (vocal::Mora) == sizeof (CarveMora));
        static_assert (sizeof (vocal::Expression) == sizeof (CarveVocalExpression)
                       && offsetof (vocal::Expression, end) == offsetof (CarveVocalExpression, end)
                       && offsetof (vocal::Expression, over) == offsetof (CarveVocalExpression, over));
        static_assert (sizeof (vocal::SungNote) == sizeof (CarveVocalSungNote)
                       && offsetof (vocal::SungNote, midi) == offsetof (CarveVocalSungNote, midi)
                       && offsetof (vocal::SungNote, mora) == offsetof (CarveVocalSungNote, mora)
                       && offsetof (vocal::SungNote, dyn) == offsetof (CarveVocalSungNote, dyn)
                       && offsetof (vocal::SungNote, open) == offsetof (CarveVocalSungNote, open)
                       && offsetof (vocal::SungNote, speed) == offsetof (CarveVocalSungNote, speed)
                       && offsetof (vocal::SungNote, hasExpression) == offsetof (CarveVocalSungNote, has_expression)
                       && offsetof (vocal::SungNote, x) == offsetof (CarveVocalSungNote, x));
        static_assert (sizeof (vocal::PlanState) == sizeof (CarveVocalPlanState)
                       && offsetof (vocal::PlanState, nasal) == offsetof (CarveVocalPlanState, nasal)
                       && offsetof (vocal::PlanState, abdOpen) == offsetof (CarveVocalPlanState, abd_open)
                       && offsetof (vocal::PlanState, hold) == offsetof (CarveVocalPlanState, hold));

        plugins::useEnglishDictionary();
        juce::Random random (20261214);

        static const char* const kana[] = { "あ", "い", "う", "え", "お", "か", "き", "さ", "し", "た", "ち", "つ", "な", "に",
                                            "は", "ひ", "ふ", "ま", "や", "ゆ", "ら", "り", "わ", "ん", "きゃ", "しゅ", "ちょ",
                                            "が", "ざ", "じ", "だ", "ば", "ぱ", "ぴゃ", "っ", "ー", "にゃ", "りょ", "ヴぁ",
                                            "てぃ", "ka", "shi", "tsu", "n" };
        static const char* const words[] = { "twinkle", "little", "star", "strengths", "world", "sixths", "spring", "love",
                                             "this", "the", "measure", "sing", "singing", "found", "hold", "time", "fire",
                                             "boy", "you", "we", "child", "jump", "ask", "voice", "oh", "rhythm", "bottle",
                                             "water", "dancing", "+", "+~", "+*" };
        std::vector<vocal::Mora> pool;
        for (const auto* k : kana)
            for (const auto& m : vocal::parseLyrics (k))
                pool.push_back (m);
        for (const auto* w : words)
            for (const auto& m : vocal::parseEnglish (w))
                pool.push_back (m);

        const char vowels[] = { 'a', 'i', 'u', 'e', 'o', 'N', 'Q', '-', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
        auto anyMora = [&]
        {
            if (random.nextInt (3) != 0)
                return pool[(size_t) random.nextInt ((int) pool.size())];
            vocal::Mora m;
            m.c = (vocal::Cons) random.nextInt (32);
            m.pal = random.nextBool();
            m.v = vowels[random.nextInt ((int) std::size (vowels))];
            m.en = random.nextBool();
            m.nPre = (std::uint8_t) random.nextInt (4);
            m.nCoda = (std::uint8_t) random.nextInt (5);
            for (auto& c : m.pre)
                c = (vocal::Cons) random.nextInt (32);
            for (auto& c : m.coda)
                c = (vocal::Cons) random.nextInt (32);
            m.v2 = random.nextInt (3) == 0 ? (char) (1 + random.nextInt (13)) : (char) 0;
            m.stress = (std::uint8_t) random.nextInt (3);
            return m;
        };
        auto anyNote = [&] (double t)
        {
            vocal::SungNote n;
            n.t = t;
            n.dur = random.nextInt (8) == 0 ? 0.01 + random.nextDouble() * 0.1 : 0.05 + random.nextDouble() * 1.8;
            n.midi = 36 + random.nextInt (48);
            n.mora = anyMora();
            n.dyn = 0.3 + random.nextDouble() * 1.2;
            n.open = random.nextInt (3) == 0;
            n.speed = random.nextBool() ? 1.0 : random.nextInt (10) == 0 ? -0.5 * random.nextDouble() : 0.4 + random.nextDouble() * 2.1;
            n.hasExpression = random.nextBool();
            if (n.hasExpression)
            {
                auto& x = n.x;
                x.scoop = random.nextBool() ? 0.0 : random.nextDouble() * 1.5;
                x.accent = random.nextDouble();
                x.end = (vocal::Expression::End) random.nextInt (3);
                x.endDepth = random.nextDouble() * 1.5;
                x.vib = random.nextInt (4) == 0 ? 0.0 : random.nextDouble() * 1.2;
                x.g = 0.5 + random.nextDouble() * 0.8;
                x.bounce = random.nextDouble() * 1.5;
                x.over = random.nextBool() ? 0.0 : random.nextDouble();
            }
            return n;
        };
        auto anyState = [&]
        {
            vocal::PlanState st;
            st.vowel = random.nextInt (4) == 0 ? -1 : (int) (unsigned char) vowels[random.nextInt ((int) std::size (vowels))];
            st.nasal = random.nextBool() ? -1 : random.nextInt (10);
            st.abdOpen = random.nextBool();
            for (auto& h : st.hold)
                h = (std::int8_t) (random.nextBool() ? -1 : random.nextInt (10));
            return st;
        };

        size_t calls = 0, events = 0, differing = 0;
        auto sameEvents = [] (const vocal::EventList& a, const CarveVocalEvent* b, int nb)
        {
            if (a.size != nb)
                return false;
            for (int i = 0; i < nb; ++i)
            {
                const auto& x = a.events[i];
                const auto& y = b[i];
                if (std::bit_cast<std::uint64_t> (x.t) != std::bit_cast<std::uint64_t> (y.t) || (int) x.kind != (int) y.kind
                    || x.target != y.target || std::bit_cast<std::uint64_t> (x.value) != std::bit_cast<std::uint64_t> (y.value)
                    || std::bit_cast<std::uint64_t> (x.duration) != std::bit_cast<std::uint64_t> (y.duration))
                    return false;
            }
            return true;
        };
        auto sameState = [] (const vocal::PlanState& a, const CarveVocalPlanState& b)
        {
            return a.vowel == b.vowel && a.nasal == b.nasal && a.abdOpen == (b.abd_open != 0)
                   && std::equal (a.hold.begin(), a.hold.end(), b.hold);
        };
        auto asCarve = [] (const vocal::SungNote* n) { return reinterpret_cast<const CarveVocalSungNote*> (n); };

        // One planNote both ways, from the same state; the C++'s state carried on.
        std::array<CarveVocalEvent, vocal::EventList::capacity> out {};
        auto planBoth = [&] (const vocal::SungNote& n, const vocal::SungNote* prev, const vocal::SungNote* next,
                             vocal::PlanState& st, double center)
        {
            CarveVocalPlanState rustState;
            std::memcpy (&rustState, &st, sizeof (rustState));
            vocal::EventList list;
            vocal::planNote (n, prev, next, st, center, list);
            const auto count = carve_vocal_plan_note (asCarve (&n), asCarve (prev), asCarve (next), &rustState, center, out.data());
            ++calls;
            events += (size_t) list.size;
            if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
                ++differing;
        };

        // Notes alone, with made-up neighbours and states.
        for (int i = 0; i < 40000; ++i)
        {
            const auto n = anyNote (2.0 + random.nextDouble() * 6.0);
            auto prev = anyNote (0.0);
            prev.t = n.t - prev.dur - (random.nextInt (3) == 0 ? random.nextDouble() * 1.2 : random.nextDouble() * 0.15 - 0.03);
            auto next = anyNote (n.t + n.dur + (random.nextInt (3) == 0 ? random.nextDouble() * 1.2 : random.nextDouble() * 0.15));
            auto st = anyState();
            planBoth (n, random.nextInt (4) == 0 ? nullptr : &prev, random.nextInt (4) == 0 ? nullptr : &next, st,
                      45.0 + random.nextDouble() * 25.0);
        }

        // Chains, the state carried along: live keys (held, joined to the
        // one before as the kernel joins them, released) and a part's notes
        // (each with the next, and an expression).
        for (int chain = 0; chain < 4000; ++chain)
        {
            vocal::PlanState st;
            const auto center = 45.0 + random.nextDouble() * 25.0;
            const bool live = random.nextBool();
            double t = random.nextDouble();
            std::vector<vocal::SungNote> notes;
            for (int k = 0, count = 2 + random.nextInt (12); k < count; ++k)
            {
                auto n = anyNote (t);
                if (live)
                {
                    n.open = true;
                    n.dur = 1.0;
                    n.hasExpression = false;
                }
                notes.push_back (n);
                t += (live ? 0.05 + random.nextDouble() * 0.6 : n.dur) + (random.nextInt (3) == 0 ? random.nextDouble() * 0.9 : 0.0);
            }
            for (size_t k = 0; k < notes.size(); ++k)
            {
                const auto* prev = k > 0 ? &notes[k - 1] : nullptr;
                const auto* next = ! live && k + 1 < notes.size() ? &notes[k + 1] : nullptr;
                planBoth (notes[k], prev, next, st, center);

                // A live key let go: the short release, from where the state is.
                if (live && random.nextBool())
                {
                    CarveVocalPlanState rustState;
                    std::memcpy (&rustState, &st, sizeof (rustState));
                    vocal::EventList list;
                    const auto te = notes[k].t + 0.15 + random.nextDouble() * 0.5;
                    vocal::planRelease (te, 0.6, 9, st, list);
                    const auto count = carve_vocal_plan_release (te, 0.6, 9, &rustState, -1, 0, out.data());
                    ++calls;
                    events += (size_t) list.size;
                    if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
                        ++differing;
                }
            }
        }

        // planRelease in full, leadTime and pressureFor.
        for (int i = 0; i < 20000; ++i)
        {
            auto st = anyState();
            CarveVocalPlanState rustState;
            std::memcpy (&rustState, &st, sizeof (rustState));
            const auto te = random.nextDouble() * 8.0, dur = random.nextDouble() * 2.5;
            const auto gap = random.nextInt (5) == 0 ? 9.0 : random.nextDouble() * 1.5;
            const bool narrow = random.nextBool(), quick = random.nextBool();
            vocal::EventList list;
            vocal::planRelease (te, dur, gap, st, narrow, quick, list);
            const auto count = carve_vocal_plan_release (te, dur, gap, &rustState, narrow ? 1 : 0, quick ? 1 : 0, out.data());
            ++calls;
            events += (size_t) list.size;
            if (! sameEvents (list, out.data(), count) || ! sameState (st, rustState))
                ++differing;

            const auto mora = anyMora();
            ++calls;
            if (std::bit_cast<std::uint64_t> (vocal::leadTime (mora))
                != std::bit_cast<std::uint64_t> (carve_vocal_lead_time (reinterpret_cast<const CarveMora*> (&mora))))
                ++differing;

            const auto midi = 30 + random.nextInt (60);
            const auto center = 40.0 + random.nextDouble() * 30.0, dyn = random.nextDouble() * 1.5;
            const auto vowel = vowels[random.nextInt ((int) std::size (vowels))];
            ++calls;
            if (std::bit_cast<std::uint64_t> (vocal::pressureFor (midi, vowel, center, dyn))
                != std::bit_cast<std::uint64_t> (carve_vocal_pressure_for (midi, (std::uint8_t) vowel, center, dyn)))
                ++differing;
        }

        const auto same = differing == 0 && events > 0;
        std::cout << (same ? "  same    " : "  DIFFER  ") << "vocal planners: " << calls << " calls, " << events << " events";
        if (differing > 0)
            std::cout << ", " << differing << " calls differ";
        std::cout << "\n";
        return same;
    }

    bool checkVocalModel()
    {
        Result total, totalNative;
        int seed = 1;
        auto add = [] (Result& to, const Result& r)
        {
            to.samples += r.samples;
            to.differing += r.differing;
            to.largest = juce::jmax (to.largest, r.largest);
            to.metersDiffer += r.metersDiffer;
            to.peak = juce::jmax (to.peak, r.peak);
        };

        for (const auto rate : { 44100.0, 48000.0, 96000.0 })
            for (const auto moves : { Moves::defaults, Moves::fixed, Moves::fixed, Moves::everyBlock })
            {
                const auto [r, n] = compareVocal (rate, moves, seed++, nullptr);
                add (total, r);
                add (totalNative, n);
            }

        for (const auto& preset : plugins::presets::banks::vocalModel().presets)
        {
            const auto [r, n] = compareVocal (48000.0, Moves::preset, seed++, &preset);
            add (total, r);
            add (totalNative, n);
            if (r.peak <= 0.0f)
                ++total.silentPresets;
        }

        auto report = [] (const char* what, const Result& t)
        {
            const auto same = t.differing == 0 && t.metersDiffer == 0 && t.peak > 0.0f && t.silentPresets == 0;
            std::cout << (same ? "  same    " : "  DIFFER  ") << what << ": " << t.samples << " samples";
            if (! same)
                std::cout << ", " << t.differing << " differ, by up to " << juce::Decibels::gainToDecibels (t.largest, -400.0f) << " dBFS";
            if (t.metersDiffer > 0)
                std::cout << ", the editor's pitch differs after " << t.metersDiffer << " blocks";
            std::cout << ", peak " << juce::Decibels::gainToDecibels (t.peak, -400.0f) << " dBFS";
            if (t.silentPresets > 0)
                std::cout << ", " << t.silentPresets << " preset renders SILENT";
            std::cout << "\n";
            return same;
        };

        const auto voiceSame = report (plugins::VocalModelKernel::info.xmlTypeName, total);
        const auto kernelSame = report ("carveVocalModel (native kernel)", totalNative);
        return voiceSame && kernelSame;
    }

    //==========================================================================
    // The UTAU singer. What it sings is synthesised before it plays (WORLD,
    // on the singer's workers), and stays the app's: the two sides play the
    // same snippets, each from a table of its own (so the playing counts the
    // singer frees by can be compared too), and the same live-note
    // recording.
    struct UtauSound
    {
        juce::AudioBuffer<float> audio;
        double sampleRate = 44100.0;
    };

    // A voice-like note: the harmonics of a pitch near the phrase's, faded
    // in and out as a synthesised note is, at one of the rates a bank is
    // recorded at; now and then very short, one sample, or silent.
    UtauSound syntheticUtauNote (juce::Random& r, double renderRate, double phraseHz)
    {
        UtauSound s;
        const double rates[] { 44100.0, 48000.0, 22050.0, 96000.0, renderRate };
        s.sampleRate = rates[r.nextInt ((int) std::size (rates))];
        const auto kind = r.nextInt (16);
        const auto seconds = kind == 0 ? 0.0 : kind == 1 ? 0.001 + 0.02 * r.nextDouble() : 0.08 + 1.2 * r.nextDouble();
        const auto length = juce::jmax (1, (int) (seconds * s.sampleRate));
        s.audio.setSize (1, length);
        s.audio.clear();

        if (kind == 2)
            return s;   // silent: nothing to line up with

        const auto hz = r.nextInt (6) == 0 ? 80.0 + 700.0 * r.nextDouble()
                                           : phraseHz * (1.0 + 0.04 * (r.nextDouble() - 0.5));
        const auto phase = r.nextDouble() * juce::MathConstants<double>::twoPi;
        const auto level = 0.1 + 0.5 * r.nextDouble();
        const auto fade = juce::jmax (1, length / 8);

        for (int i = 0; i < length; ++i)
        {
            const auto t = i / s.sampleRate;
            const auto bend = 1.0 + 0.01 * std::sin (t * 5.5 * juce::MathConstants<double>::twoPi);
            double v = 0.0;
            for (int k = 1; k <= 6; ++k)
                v += std::sin (k * (hz * bend * t * juce::MathConstants<double>::twoPi + phase)) / k;
            const auto envelope = juce::jmin (1.0, (double) i / fade, (double) (length - 1 - i) / fade);
            s.audio.setSample (0, i, (float) (v * level * envelope));
        }

        return s;
    }

    // Notes synthesised from a real voicebank, when this machine has one:
    // $CARVE_UTAU_BANK, or the first under ~/utau that sings か. Lyrics,
    // pitches, glides, drawn pitch and every knob of the voice at random,
    // each note synthesised as the singer would; and the bank's live-note
    // recording. Made once for every render.
    struct RealUtauNotes
    {
        std::vector<UtauSound> notes;
        std::shared_ptr<const voice::RawSample> live;
    };

    const RealUtauNotes& realUtauNotes()
    {
        static const RealUtauNotes made = []
        {
            RealUtauNotes real;
            juce::Array<juce::File> candidates;

            if (const auto env = juce::SystemStats::getEnvironmentVariable ("CARVE_UTAU_BANK", {}); env.isNotEmpty())
                candidates.add (juce::File (env));
            else
            {
                candidates = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                                 .getChildFile ("utau").findChildFiles (juce::File::findDirectories, false);
                candidates.sort();
            }

            std::shared_ptr<const voice::Voicebank> bank;
            for (const auto& folder : candidates)
            {
                juce::String error;
                if (auto loaded = voice::Voicebank::load (folder, error);
                    loaded != nullptr && loaded->resolve (juce::String (juce::CharPointer_UTF8 ("か")), {}, 60) != nullptr)
                {
                    bank = loaded;
                    break;
                }
            }

            if (bank == nullptr)
                return real;

            juce::Random r (2026);
            const char* const lyrics[] = { "あ", "か", "さ", "い", "う", "ら", "ん", "て", "の", "きゃ", "ま", "え" };
            juce::String previous;

            for (int i = 0; i < 16; ++i)
            {
                const auto lyric = juce::String (juce::CharPointer_UTF8 (lyrics[r.nextInt ((int) std::size (lyrics))]));
                const auto midi = 55 + r.nextInt (20);
                const auto* entry = bank->resolve (lyric, previous, midi);
                previous = r.nextInt (3) == 0 ? juce::String() : lyric;

                if (entry == nullptr)
                    continue;

                voice::NoteRender request;
                request.entry = *entry;
                request.preutterMs = entry->preutterMs;
                request.noteLengthMs = 150.0 + 650.0 * r.nextDouble();
                request.lengthMs = request.preutterMs + request.noteLengthMs;
                request.targetHz = voice::hzForMidiNote (midi);
                if (r.nextBool())
                    request.fromHz = voice::hzForMidiNote (midi + r.nextInt (9) - 4);
                request.gain = 0.4f + 0.8f * r.nextFloat();
                request.fadeInMs = entry->overlapMs;
                request.fadeOutMs = 30.0;
                request.gender = r.nextInt (3) == 0 ? 0.0 : 120.0 * r.nextDouble() - 60.0;
                request.breath = 100.0 * r.nextDouble();
                request.brightness = r.nextInt (3) == 0 ? 0.0 : 200.0 * r.nextDouble() - 100.0;
                request.modulation = 100.0 * r.nextDouble();
                request.normalize = r.nextBool() ? 0.0 : 86.0;
                request.vibrato = r.nextBool() ? 0.0 : 100.0 * r.nextDouble();
                request.vibratoRate = 3.0 + 5.0 * r.nextDouble();
                request.portamentoMs = 200.0 * r.nextDouble();
                request.snap = r.nextInt (4) == 0 ? 100.0 * r.nextDouble() : 0.0;
                request.overshoot = 100.0 * r.nextDouble();
                request.scoop = 100.0 * r.nextDouble();
                if (r.nextInt (4) == 0)
                    for (double ms = 0.0; ms < request.lengthMs; ms += voice::NoteRender::pitchStepMs)
                        request.pitchCents.push_back ((float) (80.0 * std::sin (ms * 0.01)));

                juce::String error;
                if (auto rendered = voice::renderNote (request, error))
                {
                    UtauSound sound;
                    sound.audio = std::move (rendered->audio);
                    sound.sampleRate = rendered->sampleRate;
                    real.notes.push_back (std::move (sound));
                }
            }

            if (const auto* entry = bank->getPreviewEntry())
            {
                juce::String error;
                if (auto raw = voice::readRawSample (*entry, error))
                    real.live = std::make_shared<const voice::RawSample> (std::move (*raw));
            }

            return real;
        }();

        return made;
    }

    // A live-note recording: the real bank's, or a made one (whose pitch
    // may be unknown, hz 0, which plays nothing), or none.
    std::shared_ptr<const voice::RawSample> utauLiveSample (juce::Random& r, double renderRate)
    {
        const auto choice = r.nextInt (8);
        if (choice == 0)
            return nullptr;

        const auto& real = realUtauNotes();
        if (choice < 4 && real.live != nullptr)
            return real.live;   // shared by both sides, as by two singers of one bank

        auto raw = std::make_shared<voice::RawSample>();
        auto made = syntheticUtauNote (r, renderRate, 120.0 + 300.0 * r.nextDouble());
        raw->audio = std::move (made.audio);
        raw->sampleRate = made.sampleRate;
        raw->hz = r.nextInt (8) == 0 ? 0.0 : 100.0 + 400.0 * r.nextDouble();
        return raw;
    }

    // One render: a phrase of snippets (some not ready until later, some
    // never in the table, some ids past it) triggered as the sync places
    // them, overlapping so each joins the one before, some again later with
    // a skip, as a seek does; live keys on the recording, which the bank
    // swaps now and then; the dynamics (CC 11), the Gain knob moving, all
    // notes and all sound off; mono, stereo or three channels.
    Result compareUtau (double sampleRate, int seed)
    {
        using K = plugins::UtauKernel;
        using Port = kernels::RustPort<K>;

        juce::Random random (seed);
        const int length = (int) (sampleRate * 6.0);
        constexpr int maxBlock = 512;

        // Before the kernels: they let go of their voices' snippets when
        // they go.
        K::Shared original, port;
        std::vector<std::unique_ptr<K::Snippet>> owned;
        std::vector<int> ids, notReady;

        const auto phraseHz = 110.0 + 330.0 * random.nextDouble();
        const auto& real = realUtauNotes();

        for (int c = 0, count = 4 + random.nextInt (16); c < count; ++c)
        {
            int id = 0;
            do
                id = random.nextInt (K::maxSnippets);
            while (std::find (ids.begin(), ids.end(), id) != ids.end());

            const auto sound = ! real.notes.empty() && random.nextBool()
                                   ? &real.notes[(size_t) random.nextInt ((int) real.notes.size())]
                                   : nullptr;
            const auto made = sound == nullptr ? syntheticUtauNote (random, sampleRate, phraseHz) : UtauSound {};
            const auto ready = random.nextInt (8) != 0;

            const auto& from = sound != nullptr ? sound->audio : made.audio;

            for (auto* shared : { &original, &port })
            {
                auto snippet = std::make_unique<K::Snippet>();
                snippet->audio.setSize (1, from.getNumSamples());
                snippet->audio.copyFrom (0, 0, from, 0, 0, from.getNumSamples());
                snippet->sampleRate = sound != nullptr ? sound->sampleRate : made.sampleRate;
                snippet->ready.store (ready);
                shared->table[(size_t) id].store (snippet.get());
                owned.push_back (std::move (snippet));
            }

            ids.push_back (id);
            if (! ready)
                notReady.push_back (id);
        }

        {
            const auto liveSeed = random.nextInt();
            juce::Random forOriginal (liveSeed), forPort (liveSeed);
            original.liveSample.publish (utauLiveSample (forOriginal, sampleRate));
            port.liveSample.publish (utauLiveSample (forPort, sampleRate));
        }

        auto setGain = [&] (float gain)
        {
            original.outputGain.store (gain);
            port.outputGain.store (gain);
        };
        setGain (random.nextBool() ? 1.0f : juce::Decibels::decibelsToGain (48.0f * random.nextFloat() - 24.0f));

        struct Trigger
        {
            int sample, id;
            double skip;
        };
        std::vector<Trigger> triggers;

        for (double at = 0.02 + 0.2 * random.nextDouble(); at < length / sampleRate - 0.1;
             at += 0.04 + 0.5 * random.nextDouble())
        {
            const auto pick = random.nextInt (12);
            const auto id = pick == 0   ? random.nextInt (K::maxSnippets)                     // most likely not in the table
                            : pick == 1 ? K::maxSnippets + random.nextInt ((1 << 21) - K::maxSnippets)   // past it
                                        : ids[(size_t) random.nextInt ((int) ids.size())];
            const auto sample = (int) std::lround (at * sampleRate);
            triggers.push_back ({ sample, id, 0.0 });

            if (random.nextInt (8) == 0)
                triggers.push_back ({ sample, id, 0.0 });   // twice at once

            // A seek into the note: played again later, its start skipped.
            if (random.nextInt (5) == 0)
                triggers.push_back ({ sample + (int) (sampleRate * (0.2 + random.nextDouble())), id,
                                      random.nextDouble() * 0.5 });
        }

        std::stable_sort (triggers.begin(), triggers.end(), [] (const Trigger& a, const Trigger& b) { return a.sample < b.sample; });

        std::optional<K> cpp;
        std::optional<Port> rust;
        cpp.emplace (original);
        rust.emplace (port);
        const kernels::ProcessSpec spec { sampleRate, maxBlock, {} };
        cpp->prepare (spec);
        rust->prepare (spec);

        const auto numChannels = random.nextInt (5) == 0 ? 1 : random.nextInt (8) == 0 ? 3 : 2;
        std::vector<float> outCpp[3], outRust[3];
        for (int ch = 0; ch < 3; ++ch)
        {
            outCpp[ch].assign ((size_t) length, 0.0f);
            outRust[ch].assign ((size_t) length, 0.0f);
        }

        Result result;
        std::vector<int> held;
        size_t nextTrigger = 0;

        for (int start = 0; start < length;)
        {
            const auto n = juce::jmin (length - start, 1 + random.nextInt (maxBlock));
            std::vector<juce::MidiMessage> messages;

            while (nextTrigger < triggers.size() && triggers[nextTrigger].sample < start + n)
            {
                const auto& t = triggers[nextTrigger++];
                auto m = K::createTrigger (t.id, t.skip);
                m.setTimeStamp (juce::jmax (0, t.sample - start) / sampleRate);
                messages.push_back (m);
            }

            auto at = [&random, n, sampleRate] { return random.nextInt (n + 1) / sampleRate; };

            // Live keys now and then: some let go, some with velocity 0,
            // some for keys not held.
            if (random.nextInt (30) == 0)
            {
                juce::MidiMessage m;
                const auto r = random.nextInt (10);
                if (r < 5 || held.empty())
                {
                    m = juce::MidiMessage::noteOn (1, 48 + random.nextInt (30), (juce::uint8) (1 + random.nextInt (127)));
                    held.push_back (m.getNoteNumber());
                }
                else if (r < 8)
                {
                    m = r == 7 ? juce::MidiMessage::noteOn (1, held.back(), (juce::uint8) 0) : juce::MidiMessage::noteOff (1, held.back());
                    held.pop_back();
                }
                else
                    m = juce::MidiMessage::noteOff (1, 30 + random.nextInt (60));
                m.setTimeStamp (at());
                messages.push_back (m);
            }

            // The dynamics.
            if (random.nextInt (12) == 0)
            {
                auto m = juce::MidiMessage::controllerEvent (1, 11, random.nextInt (128));
                m.setTimeStamp (at());
                messages.push_back (m);
            }

            if (random.nextInt (400) == 0)
            {
                auto m = random.nextBool() ? juce::MidiMessage::allNotesOff (1) : juce::MidiMessage::allSoundOff (1);
                m.setTimeStamp (at());
                messages.push_back (m);
                held.clear();
            }

            // A note finishes synthesising.
            if (! notReady.empty() && random.nextInt (60) == 0)
            {
                const auto id = notReady.back();
                notReady.pop_back();
                original.table[(size_t) id].load()->ready.store (true);
                port.table[(size_t) id].load()->ready.store (true);
            }

            // Another bank's recording, while keys may be held.
            if (random.nextInt (150) == 0)
            {
                const auto liveSeed = random.nextInt();
                juce::Random forOriginal (liveSeed), forPort (liveSeed);
                original.liveSample.publish (utauLiveSample (forOriginal, sampleRate));
                port.liveSample.publish (utauLiveSample (forPort, sampleRate));
            }

            // The Gain knob turned.
            if (random.nextInt (100) == 0)
                setGain (juce::Decibels::decibelsToGain (48.0f * random.nextFloat() - 24.0f));

            std::stable_sort (messages.begin(), messages.end(),
                              [] (const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
            std::vector<const juce::MidiMessage*> pointers;
            for (const auto& m : messages)
                pointers.push_back (&m);

            float* a[3] = { outCpp[0].data() + start, outCpp[1].data() + start, outCpp[2].data() + start };
            float* b[3] = { outRust[0].data() + start, outRust[1].data() + start, outRust[2].data() + start };

            kernels::ProcessBlock block;
            block.numChannels = numChannels;
            block.numSamples = n;
            block.midi = kernels::MidiView (pointers.data(), pointers.size());
            block.allNotesOff = random.nextInt (500) == 0;

            block.channels = a;
            cpp->process (block);
            block.channels = b;
            rust->process (block);

            // What the singer frees by: how many voices read each snippet.
            for (const auto id : ids)
                if (original.table[(size_t) id].load()->playing.load() != port.table[(size_t) id].load()->playing.load())
                {
                    ++result.metersDiffer;
                    break;
                }

            start += n;
        }

        // Gone, every snippet is let go of.
        cpp.reset();
        rust.reset();
        for (const auto id : ids)
            if (original.table[(size_t) id].load()->playing.load() != 0 || port.table[(size_t) id].load()->playing.load() != 0)
            {
                ++result.metersDiffer;
                break;
            }

        for (int ch = 0; ch < numChannels; ++ch)
            for (size_t i = 0; i < (size_t) length; ++i)
            {
                ++result.samples;
                result.peak = juce::jmax (result.peak, std::abs (outCpp[ch][i]));
                if (! juce::exactlyEqual (outCpp[ch][i], outRust[ch][i]))
                {
                    ++result.differing;
                    result.largest = juce::jmax (result.largest, std::abs (outCpp[ch][i] - outRust[ch][i]));
                }
            }

        return result;
    }

    bool checkUtau()
    {
        Result total;
        int seed = 1;

        for (const auto rate : { 44100.0, 48000.0, 96000.0, 22050.0 })
            for (int i = 0; i < 4; ++i)
            {
                const auto r = compareUtau (rate, seed++);
                total.samples += r.samples;
                total.differing += r.differing;
                total.largest = juce::jmax (total.largest, r.largest);
                total.metersDiffer += r.metersDiffer;
                total.peak = juce::jmax (total.peak, r.peak);
            }

        const auto same = total.differing == 0 && total.metersDiffer == 0 && total.peak > 0.0f;
        std::cout << (same ? "  same    " : "  DIFFER  ") << plugins::UtauKernel::info.xmlTypeName << ": "
                  << total.samples << " samples";
        if (! same)
            std::cout << ", " << total.differing << " differ, by up to "
                      << juce::Decibels::gainToDecibels (total.largest, -400.0f) << " dBFS";
        if (total.metersDiffer > 0)
            std::cout << ", the snippets' playing counts differ after " << total.metersDiffer << " blocks";
        std::cout << ", peak " << juce::Decibels::gainToDecibels (total.peak, -400.0f) << " dBFS";
        if (const auto real = realUtauNotes().notes.size(); real > 0)
            std::cout << ", " << real << " notes from a real voicebank";
        else
            std::cout << ", no real voicebank (CARVE_UTAU_BANK, ~/utau): made-up notes only";
        std::cout << "\n";
        return same;
    }

    // A number as JSON, exactly: 17 significant digits read back to the same
    // double, and in scientific notation so juce::JSON's reading (which
    // counts the zeros after a point among the 18 digits it keeps) keeps
    // them all too.
    std::string exactJson (double v)
    {
        char text[40];
        std::snprintf (text, sizeof (text), "%.16e", v);
        return text;
    }

    // `patch` as carve-core's spec (instruments::gabber_kick::patch_from_json):
    // the fields exactly, the stages either as the plugin tree keeps them
    // (stagesToJson's text, whose numbers juce::JSON has rounded) or with
    // their numbers exact, which carve-core then rounds as that JSON would.
    std::string kickSpec (const plugins::gabber::Patch& p, bool stagesAsStored)
    {
        std::string spec = "{\"type\":\"gabberKick\",\"base\":" + exactJson (p.base) + ",\"sweep\":" + exactJson (p.sweep)
                         + ",\"pitchDecay\":" + exactJson (p.pitchDecay) + ",\"attack\":" + exactJson (p.attack)
                         + ",\"duration\":" + exactJson (p.duration) + ",\"click\":" + exactJson (p.click)
                         + ",\"noise\":" + exactJson (p.noise) + ",\"gain\":" + exactJson (p.gain)
                         + ",\"normalize\":" + (p.normalize ? "true" : "false") + ",\"stages\":";

        if (stagesAsStored)
            return spec + plugins::gabber::stagesToJson (p.stages).toStdString() + "}";

        spec += "[";
        for (size_t i = 0; i < p.stages.size(); ++i)
        {
            const auto& st = p.stages[i];
            spec += std::string (i > 0 ? "," : "") + "{\"enabled\":" + (st.enabled ? "true" : "false")
                  + ",\"startFreq\":" + exactJson (st.startFreq) + ",\"endFreq\":" + exactJson (st.endFreq)
                  + ",\"startGain\":" + exactJson (st.startGain) + ",\"endGain\":" + exactJson (st.endGain)
                  + ",\"q\":" + exactJson (st.q) + ",\"drive\":" + exactJson (st.drive) + ",\"mix\":" + exactJson (st.mix)
                  + ",\"output\":" + exactJson (st.output) + ",\"shape\":\"" + plugins::gabber::getShapeName (st.shape)
                  + "\",\"points\":[";
            for (size_t j = 0; j < st.points.size(); ++j)
                spec += std::string (j > 0 ? "," : "") + "[" + exactJson (st.points[j].x) + "," + exactJson (st.points[j].y) + "]";
            spec += "]}";
        }
        return spec + "]}";
    }

    // How two renders of a kick differ, into `total`.
    void compareKicks (const std::vector<float>& cpp, const std::vector<float>& rust, Result& total)
    {
        if (cpp.size() != rust.size())
        {
            // Of another length: every sample counts as differing.
            total.samples += cpp.size();
            total.differing += juce::jmax (cpp.size(), rust.size());
            total.largest = 1.0f;
            return;
        }

        for (size_t i = 0; i < cpp.size(); ++i)
        {
            ++total.samples;
            total.peak = juce::jmax (total.peak, std::abs (cpp[i]));
            if (! juce::exactlyEqual (cpp[i], rust[i]))
            {
                ++total.differing;
                total.largest = juce::jmax (total.largest, std::abs (cpp[i] - rust[i]));
            }
        }
    }

    // The Kick Designer's offline render: each factory preset and random
    // patches (randomKickPatch) at several rates, by gabber::render and by
    // carve-core as the app renders (GabberKickPlugin::renderWithCore), with
    // the peak and whether it was limited. Then the stages through the
    // plugin tree's JSON: the C++ reads stagesToJson's text back
    // (stagesFromJson) and renders; carve-core reads the same text, and the
    // stages with their numbers exact, rounding them as that JSON does.
    bool checkKickRender()
    {
        namespace gabber = plugins::gabber;
        Result total, json;
        size_t peaksDiffer = 0, unreadable = 0;
        juce::Random random (7);

        for (const auto rate : { 44100.0, 48000.0, 96000.0, 22050.0, 32000.0 })
            for (int i = 0; i < gabber::numFactoryPresets + 12; ++i)
            {
                auto patch = i < gabber::numFactoryPresets ? gabber::getFactoryPreset (i) : randomKickPatch (random);

                const auto cpp = gabber::render (patch, rate);
                const auto rust = plugins::GabberKickPlugin::renderWithCore (patch, rate);
                compareKicks (cpp.samples, rust.samples, total);
                if (! juce::exactlyEqual (cpp.peak, rust.peak) || cpp.limited != rust.limited)
                    ++peaksDiffer;

                // Through the JSON: finite numbers only, as a tree holds.
                auto stored = patch;
                stored.stages = gabber::stagesFromJson (gabber::stagesToJson (patch.stages));
                const auto cppStored = gabber::render (stored, rate).samples;

                for (const auto asStored : { true, false })
                {
                    const auto spec = kickSpec (patch, asStored);
                    std::vector<float> fromSpec ((size_t) (1.2 * rate) + 16);
                    const auto frames = carve_gabber_render_spec (spec.c_str(), rate, fromSpec.data(), fromSpec.size());
                    if (frames == 0 || frames > fromSpec.size())
                        ++unreadable;
                    fromSpec.resize (juce::jmin (frames, fromSpec.size()));
                    compareKicks (cppStored, fromSpec, json);
                }
            }

        // A factory preset picked from the menu: its stages go into the
        // tree's JSON (patchProperties) and are read back from there, as
        // carve-core reads a spec that names the preset.
        for (int i = 0; i < gabber::numFactoryPresets; ++i)
        {
            juce::ValueTree tree ("PLUGIN");
            for (const auto& [id, value] : plugins::GabberKickPlugin::patchProperties (gabber::getFactoryPreset (i)))
                tree.setProperty (id, value, nullptr);
            const auto cpp = gabber::render (plugins::GabberKickPlugin::readPatch (tree), 48000.0).samples;
            const auto spec = "{\"type\":\"gabberKick\",\"preset\":" + std::to_string (i) + "}";
            std::vector<float> fromSpec ((size_t) (1.2 * 48000.0) + 16);
            const auto frames = carve_gabber_render_spec (spec.c_str(), 48000.0, fromSpec.data(), fromSpec.size());
            if (frames == 0 || frames > fromSpec.size())
                ++unreadable;
            fromSpec.resize (juce::jmin (frames, fromSpec.size()));
            compareKicks (cpp, fromSpec, json);
        }

        // The numbers themselves through the JSON, at every size the stages
        // hold and past them (both signs, whole numbers, either side of the
        // switch to scientific notation).
        size_t numbers = 0, numbersDiffer = 0;
        for (int i = 0; i < 200000; ++i)
        {
            const auto k = random.nextInt (6);
            auto v = k == 0 ? (double) (random.nextInt (4000) - 2000)
                            : std::pow (10.0, -7.0 + 14.0 * random.nextDouble());
            if (random.nextBool())
                v = -v;
            ++numbers;
            // In a list, as the stages are: juce::JSON::parse reads only a
            // list or an object.
            const auto viaJuce = (double) juce::JSON::parse (juce::JSON::toString (juce::Array<juce::var> { v }, true))[0];
            if (! juce::exactlyEqual (viaJuce, carve_gabber_json_round_trip (v)))
                ++numbersDiffer;
        }

        // A new generator: a tree with no patch at all plays preset 0 as it
        // is (nothing has been through the JSON), and so does carve-core
        // with a spec that names nothing.
        for (const auto rate : { 44100.0, 48000.0 })
        {
            const auto cpp = gabber::render (plugins::GabberKickPlugin::readPatch (juce::ValueTree ("PLUGIN")), rate).samples;
            std::vector<float> fromSpec ((size_t) (1.2 * rate) + 16);
            const auto frames = carve_gabber_render_spec ("{\"type\":\"gabberKick\"}", rate, fromSpec.data(), fromSpec.size());
            if (frames == 0 || frames > fromSpec.size())
                ++unreadable;
            fromSpec.resize (juce::jmin (frames, fromSpec.size()));
            compareKicks (cpp, fromSpec, json);
        }

        const auto same = total.differing == 0 && json.differing == 0 && peaksDiffer == 0 && unreadable == 0
                          && numbersDiffer == 0 && total.peak > 0.0f;
        std::cout << (same ? "  same    " : "  DIFFER  ") << "carveGabberKick's render: " << total.samples
                  << " samples, " << json.samples << " through the stages' JSON, " << numbers << " numbers";
        if (numbersDiffer > 0)
            std::cout << ", " << numbersDiffer << " numbers come back otherwise from the JSON";
        if (total.differing > 0)
            std::cout << ", " << total.differing << " differ, by up to "
                      << juce::Decibels::gainToDecibels (total.largest, -400.0f) << " dBFS";
        if (json.differing > 0)
            std::cout << ", " << json.differing << " differ through the JSON, by up to "
                      << juce::Decibels::gainToDecibels (json.largest, -400.0f) << " dBFS";
        if (peaksDiffer > 0)
            std::cout << ", the peak or the limiting differs in " << peaksDiffer << " renders";
        if (unreadable > 0)
            std::cout << ", carve-core could not read " << unreadable << " specs";
        std::cout << "\n";
        return same;
    }
} // namespace

int runRustPortChecks()
{
    // Each line out as it is written: a check that crashes would otherwise
    // take the lines before it down too, where stdout is a pipe (CI's tee).
    std::cout << std::unitbuf;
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
    failed += checkPitchShifter() ? 0 : 1;
    // Dynamics and EQ.
    failed += check<plugins::CompressorKernel>() ? 0 : 1;
    failed += check<plugins::MultibandCompressorKernel>() ? 0 : 1;
    failed += check<plugins::MultibandLimiterKernel>() ? 0 : 1;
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
    failed += check<plugins::SoundFontPortKernel>() ? 0 : 1;
    failed += check<plugins::SfzPortKernel>() ? 0 : 1;
    failed += check<plugins::BreakPortKernel>() ? 0 : 1;
    failed += check<plugins::DrumSynthPortKernel>() ? 0 : 1;
    failed += check<plugins::GabberKickPortKernel>() ? 0 : 1;
    failed += checkKickRender() ? 0 : 1;
    failed += checkVocalPlanners() ? 0 : 1;
    failed += checkVocalModel() ? 0 : 1;
    failed += checkUtau() ? 0 : 1;
    failed += checkSf2Reader() ? 0 : 1;

    std::cout << "\n" << failed << " ported type" << (failed == 1 ? "" : "s") << " differ\n";
    return failed;
}

} // namespace carve::test
