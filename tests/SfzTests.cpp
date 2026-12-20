// The SFZ player (src/kernels/sfz): the reader on text, and the kernel on
// samples made up here, each a constant level, so which region sounds can be
// read straight off the output.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "kernels/sfz/SfzKernel.h"

using namespace carve;
using namespace carve::kernels::sfz;
using Catch::Matchers::WithinAbs;

namespace
{
    constexpr double rate = 48000.0;
    constexpr int blockSize = 256;

    // A second of one level, at the player's rate, stereo.
    std::shared_ptr<const kernels::sampler::AudioData> constant (float level, int frames = 48000)
    {
        auto audio = std::make_shared<kernels::sampler::AudioData>();
        audio->sampleRate = rate;
        audio->buffer.setSize (2, frames);
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill (audio->buffer.getWritePointer (c), level, frames);
        return audio;
    }

    // The text as an instrument, each sample a level: "a.wav" 0.1, "b.wav"
    // 0.2, and so on by its first letter.
    std::shared_ptr<const Source> sourceOf (const juce::String& text)
    {
        auto instrument = std::make_shared<Instrument> (parse (text));
        auto source = std::make_shared<Source>();
        for (const auto& r : instrument->regions)
            source->audio.push_back (constant (0.1f * (float) (r.sample[0] - 'a' + 1)));
        source->instrument = std::move (instrument);
        source->serial = 1;
        source->index();
        return source;
    }

    struct Player
    {
        explicit Player (const juce::String& text)
        {
            instance.getShared().source.publish (sourceOf (text));
            instance.prepare ({ rate, blockSize });
        }

        // One block with these messages at its start; the left channel's
        // level at the block's end.
        float play (std::vector<juce::MidiMessage> midi = {})
        {
            std::vector<float> left (blockSize), right (blockSize);
            float* channels[] { left.data(), right.data() };
            std::vector<const juce::MidiMessage*> pointers;
            for (auto& m : midi)
            {
                m.setTimeStamp (0.0);
                pointers.push_back (&m);
            }

            kernels::ProcessBlock block;
            block.channels = channels;
            block.numChannels = 2;
            block.numSamples = blockSize;
            block.midi = kernels::MidiView (pointers.data(), pointers.size());
            block.parameters = parameters;
            instance.process (block);
            return left.back();
        }

        float hit (int note, int velocity = 127)
        {
            const auto level = play ({ juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity) });
            play ({ juce::MidiMessage::noteOff (1, note) });
            for (int i = 0; i < 4; ++i)
                play();   // past the release
            return level;
        }

        kernels::Instance<SfzKernel> instance;
        std::vector<float> parameters { 0.0f };
    };

    juce::MidiMessage on (int note, int velocity = 127)  { return juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity); }
    juce::MidiMessage off (int note)                      { return juce::MidiMessage::noteOff (1, note); }
} // namespace

//==============================================================================
TEST_CASE ("SFZ keys are numbers or note names, middle C being c4", "[sfz]")
{
    CHECK (parseKey ("60") == 60);
    CHECK (parseKey ("c4") == 60);
    CHECK (parseKey ("C4") == 60);
    CHECK (parseKey ("c#4") == 61);
    CHECK (parseKey ("db4") == 61);
    CHECK (parseKey ("b3") == 59);
    CHECK (parseKey ("c-1") == 0);
    CHECK (parseKey ("g9") == 127);
    CHECK (parseKey ("h4") == -1);
    CHECK (parseKey ("") == -1);
    CHECK (parseKey ("c4", 12) == 72);
}

TEST_CASE ("SFZ headers pass their opcodes down to the regions under them", "[sfz]")
{
    const auto instrument = parse (R"(
        // A comment, and /* a block
           comment */ across lines
        <control> default_path=Samples\Guitar\
        <global> volume=-6 ampeg_release=0.3
        <group> lovel=1 hivel=64
        <region> sample=soft hit.wav key=c3
        <region> sample=soft other.wav lokey=d3 hikey=e3 pitch_keycenter=d3 volume=-3
        <group> lovel=65 hivel=127 trigger=release
        <region> sample=loud.flac key=40
    )");

    REQUIRE (instrument.regions.size() == 3);

    const auto& first = instrument.regions[0];
    CHECK (first.sample == "Samples/Guitar/soft hit.wav");   // spaces kept, slashes turned
    CHECK (first.loKey == 48);
    CHECK (first.hiKey == 48);
    CHECK (first.keyCenter == 48);
    CHECK (first.hiVel == 64);
    CHECK (first.volume == -6.0f);
    CHECK (first.amp.release == 0.3f);

    const auto& second = instrument.regions[1];
    CHECK (second.loKey == 50);
    CHECK (second.hiKey == 52);
    CHECK (second.volume == -3.0f);   // the region's own over the global's

    const auto& third = instrument.regions[2];
    CHECK (third.loVel == 65);
    CHECK (third.trigger == Trigger::release);
    CHECK (third.volume == -6.0f);

    CHECK (instrument.samplePaths().size() == 3);
    CHECK (instrument.unsupported.isEmpty());
}

TEST_CASE ("SFZ #define and #include are read in place", "[sfz]")
{
    const auto instrument = parse ("#define $KEY 62\n#include \"regions.sfz\"\n<region> sample=b.wav key=$KEY",
                                   [] (const juce::String& path) -> std::optional<juce::String>
    {
        if (path == "regions.sfz")
            return "<region> sample=a.wav key=$KEY tune=10";
        return std::nullopt;
    });

    REQUIRE (instrument.regions.size() == 2);
    CHECK (instrument.regions[0].sample == "a.wav");
    CHECK (instrument.regions[0].loKey == 62);
    CHECK (instrument.regions[0].tune == 10.0f);
    CHECK (instrument.regions[1].loKey == 62);
}

TEST_CASE ("SFZ keyswitches are listed with their labels, and what is not read is named", "[sfz]")
{
    const auto instrument = parse (R"(
        <global> sw_lokey=c1 sw_hikey=d1 sw_default=c1
        <group> sw_last=c1 sw_label=Sustain
        <region> sample=a.wav lokey=40 hikey=80
        <group> sw_label=Palm Mute sw_last=d1 fil_type=lpf_2p
        <region> sample=b.wav lokey=40 hikey=80
        <effect> type=reverb
    )");

    REQUIRE (instrument.articulations.size() == 2);
    CHECK (instrument.articulations[0].key == 24);
    CHECK (instrument.articulations[0].label == "Sustain");
    CHECK (instrument.articulations[1].key == 26);
    CHECK (instrument.articulations[1].label == "Palm Mute");
    CHECK (instrument.initialSwitch() == 24);
    CHECK (instrument.isSwitchKey (25));
    CHECK_FALSE (instrument.isSwitchKey (40));
    CHECK (instrument.unsupported.contains ("fil_type"));
    CHECK (instrument.unsupported.contains ("<effect>"));
}

//==============================================================================
TEST_CASE ("The SFZ player plays the region its note and velocity fall in", "[sfz]")
{
    Player player ("<region> sample=a.wav key=60 hivel=64\n<region> sample=b.wav key=60 lovel=65\n"
                   "<region> sample=c.wav key=62");

    CHECK_THAT (player.hit (60, 127), WithinAbs (0.2, 1e-4));
    CHECK (player.hit (61) == 0.0f);
    CHECK_THAT (player.hit (62), WithinAbs (0.3, 1e-4));

    // Quieter on the soft layer: the velocity's square, as the format's
    // default amp_veltrack has it.
    const auto soft = player.hit (60, 32);
    CHECK_THAT (soft, WithinAbs (0.1 * std::pow (32.0 / 127.0, 2.0), 1e-4));
}

TEST_CASE ("The SFZ player takes round robins in turn", "[sfz]")
{
    Player player ("<group> key=38 seq_length=3\n<region> sample=a.wav seq_position=1\n"
                   "<region> sample=b.wav seq_position=2\n<region> sample=c.wav seq_position=3");

    std::vector<float> levels;
    for (int i = 0; i < 6; ++i)
        levels.push_back (player.hit (38));

    CHECK_THAT (levels[0], WithinAbs (0.1, 1e-4));
    CHECK_THAT (levels[1], WithinAbs (0.2, 1e-4));
    CHECK_THAT (levels[2], WithinAbs (0.3, 1e-4));
    CHECK_THAT (levels[3], WithinAbs (0.1, 1e-4));
}

TEST_CASE ("The SFZ player switches articulation on a switch key, which it does not sound", "[sfz]")
{
    Player player ("<global> sw_lokey=24 sw_hikey=25 sw_default=24\n"
                   "<region> sample=a.wav lokey=40 hikey=80 sw_last=24\n"
                   "<region> sample=b.wav lokey=40 hikey=80 sw_last=25\n"
                   "<region> sample=d.wav key=25");

    CHECK_THAT (player.hit (60), WithinAbs (0.1, 1e-4));
    CHECK (player.instance.getShared().currentSwitch.load() == 24);

    // The switch key is a switch; a region on it still sounds, as the format
    // has it (some libraries put a click there).
    CHECK_THAT (player.hit (25), WithinAbs (0.4, 1e-4));
    CHECK (player.instance.getShared().currentSwitch.load() == 25);
    CHECK_THAT (player.hit (60), WithinAbs (0.2, 1e-4));

    // A switch and a note in one block: the note plays the new articulation.
    const auto level = player.play ({ on (24), off (24), on (60) });
    CHECK_THAT (level, WithinAbs (0.1, 1e-4));
}

TEST_CASE ("The SFZ player starts release triggers on the note-off", "[sfz]")
{
    Player player ("<region> sample=a.wav key=50 ampeg_release=0\n<region> sample=c.wav key=50 trigger=release");

    CHECK_THAT (player.play ({ on (50) }), WithinAbs (0.1, 1e-4));
    player.play();
    CHECK_THAT (player.play ({ off (50) }), WithinAbs (0.3, 1e-4));
}

TEST_CASE ("The SFZ player chokes a group, and lets a one-shot ring past its note-off", "[sfz]")
{
    Player player ("<region> sample=a.wav key=46 group=1 off_by=2 loop_mode=one_shot\n"
                   "<region> sample=b.wav key=42 group=2 loop_mode=one_shot");

    // The open hat rings on after its note-off...
    player.play ({ on (46) });
    CHECK_THAT (player.play ({ off (46) }), WithinAbs (0.1, 1e-4));
    CHECK_THAT (player.play(), WithinAbs (0.1, 1e-4));

    // ...until the closed one cuts it, with a fade too short to hear.
    player.play ({ on (42) });
    CHECK_THAT (player.play(), WithinAbs (0.2, 1e-4));
}

TEST_CASE ("The SFZ player sustains under the pedal", "[sfz]")
{
    Player player ("<region> sample=a.wav key=60 ampeg_release=0");

    player.play ({ juce::MidiMessage::controllerEvent (1, 64, 127), on (60) });
    player.play ({ off (60) });
    CHECK_THAT (player.play(), WithinAbs (0.1, 1e-4));

    player.play ({ juce::MidiMessage::controllerEvent (1, 64, 0) });
    CHECK (player.play() == 0.0f);
}

TEST_CASE ("The SFZ player loops a looped region for as long as the note is held", "[sfz]")
{
    // 100 frames, looped from 10 to 89: without the loop, it would be over
    // within the first block.
    auto instrument = std::make_shared<Instrument> (
        parse ("<region> sample=a.wav key=60 loop_mode=loop_continuous loop_start=10 loop_end=89"));
    auto source = std::make_shared<Source>();
    source->audio.push_back (constant (0.5f, 100));
    source->instrument = instrument;
    source->serial = 1;
    source->index();

    kernels::Instance<SfzKernel> instance;
    instance.getShared().source.publish (source);
    instance.prepare ({ rate, blockSize });

    std::vector<float> left (blockSize), right (blockSize);
    float* channels[] { left.data(), right.data() };
    auto note = on (60);
    const juce::MidiMessage* pointers[] { &note };
    std::vector<float> parameters { 0.0f };

    for (int i = 0; i < 8; ++i)
    {
        kernels::ProcessBlock block;
        block.channels = channels;
        block.numChannels = 2;
        block.numSamples = blockSize;
        block.midi = i == 0 ? kernels::MidiView (pointers, 1) : kernels::MidiView();
        block.parameters = parameters;
        instance.process (block);
    }

    CHECK_THAT (left.back(), WithinAbs (0.5, 1e-4));
}

TEST_CASE ("SFZ values are held to the format's ranges", "[sfz]")
{
    const auto instrument = parse ("<region> sample=a.wav tune=1e30 pitch_keytrack=nan volume=999 ampeg_attack=-3 "
                                   "end=9223372036854775807 lokey=-5 hikey=900 hirand=7");
    REQUIRE (instrument.regions.size() == 1);
    const auto& r = instrument.regions[0];
    CHECK (r.tune == 9600.0f);
    CHECK (r.keyTrack == 100.0f);
    CHECK (r.volume == 24.0f);
    CHECK (r.amp.attack == 0.0f);
    CHECK (r.end == (juce::int64 (1) << 40));
    CHECK (r.loKey == 0);
    CHECK (r.hiKey == 127);
    CHECK (r.hiRand == 1.0f);
}
