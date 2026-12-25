// Slate and the sampler (src/kernels/slate, src/kernels/sampler), as the
// kernels the app plays (kernels::Ported, carve-core's sound):
// offline and deterministic, so checked here rather than through the engine.
// The 4OSC patches they took over from are checked moving across too
// (model/LegacyInstruments), and so are Modelled Drums kits.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "kernels/plugin/RustPort.h"
#include "kernels/sampler/Sampler.h"
#include "kernels/slate/Slate.h"
#include "model/LegacyInstruments.h"
#include "model/SongModel.h"

using namespace carve;

namespace
{
    constexpr double rate = 48000.0;
    constexpr int blockSize = 256;

    template <typename K>
    std::vector<float> defaults()
    {
        std::vector<float> values;
        for (const auto& p : K::parameters)
            values.push_back (p.defaultValue);
        return values;
    }

    // Blocks of the kernel's left channel, each block given its MIDI.
    template <typename K>
    std::vector<float> run (kernels::Instance<K>& instance, const std::vector<float>& parameters,
                            const std::vector<std::vector<juce::MidiMessage>>& midiPerBlock)
    {
        std::vector<float> out;
        std::vector<float> left (blockSize), right (blockSize);
        float* channels[] { left.data(), right.data() };

        for (const auto& midi : midiPerBlock)
        {
            kernels::ProcessBlock block;
            block.channels = channels;
            block.numChannels = 2;
            block.numSamples = blockSize;
            std::vector<const juce::MidiMessage*> pointers;
            for (const auto& m : midi)
                pointers.push_back (&m);
            block.midi = kernels::MidiView (pointers.data(), pointers.size());
            block.parameters = parameters;
            instance.process (block);
            out.insert (out.end(), left.begin(), left.end());
        }
        return out;
    }

    float peak (const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX)
    {
        float p = 0.0f;
        for (size_t i = from; i < std::min (to, x.size()); ++i)
            p = std::max (p, std::abs (x[i]));
        return p;
    }

    std::vector<std::vector<juce::MidiMessage>> noteFor (int note, int onBlock, int offBlock, int blocks)
    {
        std::vector<std::vector<juce::MidiMessage>> midi ((size_t) blocks);
        midi[(size_t) onBlock].push_back (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100));
        midi[(size_t) offBlock].push_back (juce::MidiMessage::noteOff (1, note));
        return midi;
    }
} // namespace

TEST_CASE ("Slate sounds while a note is held and goes quiet after it", "[slate]")
{
    using S = kernels::slate::Slate;
    kernels::Instance<kernels::Ported<S>> slate;
    slate.prepare ({ rate, blockSize });

    auto p = defaults<S>();
    p[S::oscillator (0, S::waveShape)] = S::waveSaw;
    p[S::ampAttack] = 0.001f;
    p[S::ampRelease] = 0.01f;

    const auto out = run (slate, p, noteFor (57, 1, 20, 40));

    CHECK (peak (out, 0, blockSize) == 0.0f);
    CHECK (peak (out, 5 * blockSize, 20 * blockSize) > 0.1f);
    CHECK (peak (out, 30 * blockSize) == 0.0f);

    for (auto s : out)
        REQUIRE (std::isfinite (s));
}

TEST_CASE ("Slate's unison stack is as loud as one voice", "[slate]")
{
    using S = kernels::slate::Slate;
    auto p = defaults<S>();
    p[S::oscillator (0, S::waveShape)] = S::waveSaw;
    p[S::ampAttack] = 0.001f;
    p[S::ampSustain] = 100.0f;

    kernels::Instance<kernels::Ported<S>> one, seven;
    one.prepare ({ rate, blockSize });
    seven.prepare ({ rate, blockSize });

    auto wide = p;
    wide[S::oscillator (0, S::unison)] = 7.0f;
    wide[S::oscillator (0, S::detune)] = 0.3f;

    // Two seconds, for the voices to drift past one another.
    const auto rmsDb = [] (const std::vector<float>& x)
    {
        double power = 0.0;
        for (auto s : x)
            power += (double) s * s;
        return 10.0 * std::log10 (power / (double) x.size());
    };
    const auto a = rmsDb (run (one, p, noteFor (48, 0, 374, 375)));
    const auto b = rmsDb (run (seven, wide, noteFor (48, 0, 374, 375)));
    CAPTURE (a, b);
    CHECK (std::abs (b - a) < 2.0);
}

TEST_CASE ("mono Slate goes back to the key still held", "[slate]")
{
    using S = kernels::slate::Slate;
    kernels::Instance<kernels::Ported<S>> slate;
    slate.prepare ({ rate, blockSize });

    auto p = defaults<S>();
    p[S::voiceMode] = S::legato;
    p[S::ampAttack] = 0.001f;
    p[S::ampRelease] = 0.01f;

    // A held, then B over it, B let go: A sounds on, never silent.
    std::vector<std::vector<juce::MidiMessage>> midi (60);
    midi[1].push_back (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    midi[10].push_back (juce::MidiMessage::noteOn (1, 67, (juce::uint8) 100));
    midi[20].push_back (juce::MidiMessage::noteOff (1, 67));
    midi[40].push_back (juce::MidiMessage::noteOff (1, 60));
    const auto out = run (slate, p, midi);

    for (int b = 5; b < 40; ++b)
        CHECK (peak (out, (size_t) b * blockSize, (size_t) (b + 1) * blockSize) > 0.05f);
    CHECK (peak (out, 50 * blockSize) == 0.0f);
}

// Every combination of modes, orders and the pedal is tried in carve-core's
// slate.rs.
TEST_CASE ("a chord held while Slate's voice mode is turned ends with its keys", "[slate]")
{
    using S = kernels::slate::Slate;

    for (const auto from : { S::mono, S::legato, S::poly })
        for (const auto to : { S::mono, S::legato, S::poly })
            for (const bool pedal : { false, true })
            {
                CAPTURE (from, to, pedal);
                kernels::Instance<kernels::Ported<S>> slate;
                slate.prepare ({ rate, blockSize });

                auto p = defaults<S>();
                p[S::ampAttack] = 0.001f;
                p[S::ampRelease] = 0.01f;

                std::vector<std::vector<juce::MidiMessage>> before (20), after (40);
                if (pedal)
                    before[0].push_back (juce::MidiMessage::controllerEvent (1, 64, 127));
                for (const int note : { 60, 64, 67 })
                {
                    before[1].push_back (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100));
                    after[10].push_back (juce::MidiMessage::noteOff (1, note));
                }
                if (pedal)
                    after[15].push_back (juce::MidiMessage::controllerEvent (1, 64, 0));

                p[S::voiceMode] = (float) from;
                run (slate, p, before);
                p[S::voiceMode] = (float) to;
                const auto out = run (slate, p, after);

                CHECK (peak (out, 0, 10 * blockSize) > 0.05f);
                CHECK (peak (out, 30 * blockSize) == 0.0f);
            }
}

TEST_CASE ("the sampler plays a published sound at its root and repitched", "[sampler]")
{
    using K = kernels::sampler::Sampler;
    kernels::Instance<kernels::Ported<K>> sampler;
    sampler.prepare ({ rate, blockSize });

    auto audio = std::make_shared<kernels::sampler::AudioData>();
    audio->sampleRate = rate;
    audio->buffer.setSize (1, 4000);
    for (int i = 0; i < 4000; ++i)
        audio->buffer.setSample (0, i, 0.5f);

    auto set = std::make_unique<kernels::sampler::SoundSet>();
    kernels::sampler::Sound sound;
    sound.audio = audio;
    sound.length = 4000;
    sound.rootNote = 60;
    sound.minNote = 48;
    sound.maxNote = 72;
    set->push_back (sound);
    sampler.getShared().publish (std::move (set));

    const auto p = defaults<K>();

    SECTION ("at its root it plays its length, at full velocity its level")
    {
        std::vector<std::vector<juce::MidiMessage>> midi (30);
        midi[0].push_back (juce::MidiMessage::noteOn (1, 60, 1.0f));
        const auto out = run (sampler, p, midi);
        CHECK (std::abs (out[100] - 0.5f) < 1.0e-4f);
        CHECK (out[3990] != 0.0f);
        CHECK (peak (out, 4100) == 0.0f);
    }

    SECTION ("an octave up it plays half as long")
    {
        std::vector<std::vector<juce::MidiMessage>> midi (30);
        midi[0].push_back (juce::MidiMessage::noteOn (1, 72, 1.0f));
        const auto out = run (sampler, p, midi);
        CHECK (out[1900] != 0.0f);
        CHECK (peak (out, 2100) == 0.0f);
    }

    SECTION ("outside its keys it is silent")
    {
        std::vector<std::vector<juce::MidiMessage>> midi (4);
        midi[0].push_back (juce::MidiMessage::noteOn (1, 30, 1.0f));
        CHECK (peak (run (sampler, p, midi)) == 0.0f);
    }

    SECTION ("a new set without the sound stops it before it is freed")
    {
        std::vector<std::vector<juce::MidiMessage>> midi (2);
        midi[0].push_back (juce::MidiMessage::noteOn (1, 60, 1.0f));
        run (sampler, p, midi);

        audio.reset();
        sampler.getShared().publish (std::make_unique<kernels::sampler::SoundSet>());
        const auto out = run (sampler, p, std::vector<std::vector<juce::MidiMessage>> (4));
        CHECK (peak (out) == 0.0f);
    }

    SECTION ("starting over keeps the sounds, not the voices")
    {
        std::vector<std::vector<juce::MidiMessage>> midi (2);
        midi[0].push_back (juce::MidiMessage::noteOn (1, 60, 1.0f));
        run (sampler, p, midi);
        sampler.reset();
        CHECK (peak (run (sampler, p, std::vector<std::vector<juce::MidiMessage>> (2))) == 0.0f);
        CHECK (peak (run (sampler, p, midi)) > 0.4f);
    }
}

TEST_CASE ("a 4OSC patch becomes a Slate one, LFO route and all", "[slate]")
{
    juce::ValueTree plugin ("PLUGIN");
    plugin.setProperty ("type", "4osc", nullptr);
    plugin.setProperty ("waveShape1", 3, nullptr);
    plugin.setProperty ("filterFreq", 80.0, nullptr);

    juce::ValueTree matrix ("MODMATRIX");
    juce::ValueTree item ("MODMATRIXITEM");
    item.setProperty ("modParam", "filterFreq", nullptr);
    item.setProperty ("modItem", "lfo1", nullptr);
    matrix.appendChild (item, nullptr);
    plugin.appendChild (matrix, nullptr);

    const auto slate = model::upgradeLegacyInstrumentState (plugin);
    CHECK (slate["type"].toString() == "carveSlate");
    CHECK ((int) slate["waveShape1"] == 3);
    CHECK ((double) slate["filterFreq"] == 80.0);
    CHECK ((int) slate["lfoDestination1"] == kernels::slate::Slate::toFilter);
    CHECK (! slate.getChildWithName ("MODMATRIX").isValid());

    // Anything else is left alone.
    juce::ValueTree other ("PLUGIN");
    other.setProperty ("type", "carveWavetable", nullptr);
    CHECK (model::upgradeLegacyInstrumentState (other) == other);
}

TEST_CASE ("a Modelled Drums generator opens as Acoustic Drums, its choked crash moved to the crash", "[drums]")
{
    // Written the way a song from before Modelled Drums was removed has it.
    auto song = model::Song::create ("Old kit");
    auto generator = song.addGenerator ("Kit", model::Generator::acousticDrumsType, nullptr);
    generator.state.setProperty ("type", "drum-model", nullptr);
    juce::ValueTree instrument ("INSTRUMENT");
    instrument.appendChild (juce::ValueTree ("PLUGIN").setProperty ("type", "carveDrumModel", nullptr), nullptr);
    generator.state.appendChild (instrument, nullptr);

    auto pattern = generator.addPattern ("Beat", 4.0, nullptr);
    pattern.addNote (0.0, 0.25, 36, 100, nullptr);
    pattern.addNote (1.0, 0.25, 52, 100, nullptr);
    pattern.addNote (2.0, 0.25, 46, 100, nullptr);

    const auto loaded = model::Song::fromXml (song.toXmlString());
    REQUIRE (loaded.has_value());

    const auto kit = loaded->getGenerators().front();
    CHECK (kit.getType() == model::Generator::acousticDrumsType);
    CHECK_FALSE (kit.state.getChildWithName ("INSTRUMENT").isValid());

    std::vector<int> pitches;
    for (const auto& note : kit.getPatterns().front().getNotes())
        pitches.push_back (note.getPitch());
    CHECK (pitches == std::vector<int> { 36, 49, 46 });
}
