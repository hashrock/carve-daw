// The SFZ player (src/kernels/sfz): the reader on text, and the kernel on
// samples made up here, each a constant level, so which region sounds can be
// read straight off the output.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "kernels/plugin/RustPort.h"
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
            source->audio.push_back (r.isSilence() ? nullptr : constant (0.1f * (float) (r.sample[0] - 'a' + 1)));
        source->instrument = std::move (instrument);
        source->serial = 1;
        source->index();
        return source;
    }

    std::vector<float> defaults()
    {
        std::vector<float> values;
        for (const auto& p : SfzKernel::parameters)
            values.push_back (p.defaultValue);
        return values;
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

        kernels::Instance<kernels::Ported<SfzKernel>> instance;
        // Each at its default, as a song that sets none has them.
        std::vector<float> parameters = defaults();

        float& controller (int cc)  { return parameters[SfzKernel::firstController + (size_t) cc]; }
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

TEST_CASE ("SFZ's *silence sounds nothing but still chokes its group", "[sfz]")
{
    // A closed hi-hat as Virtuosity Drums writes it: its own sample in a
    // group of its own, and a silence in the one the open hat is stopped by.
    const juce::String text ("<control> default_path=samples/\n"
                             "<region> sample=a.wav key=46 group=1 off_by=2 loop_mode=one_shot\n"
                             "<region> sample=b.wav key=42 group=3 loop_mode=one_shot\n"
                             "<region> sample=*silence key=42 group=2 loop_mode=one_shot\n"
                             "<region> sample=*sine key=43");
    const auto instrument = parse (text);
    REQUIRE (instrument.regions.size() == 3);
    CHECK (instrument.regions[2].isSilence());
    CHECK (instrument.samplePaths() == juce::StringArray { "samples/a.wav", "samples/b.wav" });   // no file to look for
    CHECK (instrument.unsupported == juce::StringArray { "sample=*sine" });

    Player player (text.replace ("default_path=samples/", {}));
    CHECK_THAT (player.play ({ on (46) }), WithinAbs (0.1, 1e-4));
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

    kernels::Instance<kernels::Ported<SfzKernel>> instance;
    instance.getShared().source.publish (source);
    instance.prepare ({ rate, blockSize });

    std::vector<float> left (blockSize), right (blockSize);
    float* channels[] { left.data(), right.data() };
    auto note = on (60);
    const juce::MidiMessage* pointers[] { &note };
    auto parameters = defaults();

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

TEST_CASE ("The SFZ player loops to the file's last frame, joining it to the loop's start", "[sfz]")
{
    // A ramp, so where the player reads from can be read off the output: the
    // loop is the file's last 80 frames, played at a pitch between frames.
    constexpr int frames = 100, loopStart = 20;
    auto audio = std::make_shared<kernels::sampler::AudioData>();
    audio->sampleRate = rate;
    audio->buffer.setSize (2, frames);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
            audio->buffer.setSample (c, i, (float) i / (float) frames);

    const auto last = [&] (const juce::String& mode, bool letGo)
    {
        auto source = std::make_shared<Source>();
        source->instrument = std::make_shared<Instrument> (
            parse ("<region> sample=a.wav key=60 tune=-700 ampeg_release=5 loop_start=20 loop_end=99 loop_mode=" + mode));
        source->audio.push_back (audio);
        source->serial = 1;
        source->index();

        kernels::Instance<kernels::Ported<SfzKernel>> instance;
        instance.getShared().source.publish (source);
        instance.prepare ({ rate, blockSize });

        std::vector<float> heard, left (blockSize), right (blockSize), parameters = defaults();
        float* channels[] { left.data(), right.data() };
        auto press = on (60), lift = off (60);
        for (int block = 0; block < 8; ++block)
        {
            const juce::MidiMessage* pointers[] { block == 0 ? &press : &lift };
            kernels::ProcessBlock b;
            b.channels = channels;
            b.numChannels = 2;
            b.numSamples = blockSize;
            b.midi = block == 0 || (block == 4 && letGo) ? kernels::MidiView (pointers, 1) : kernels::MidiView();
            b.parameters = parameters;
            instance.process (b);
            heard.insert (heard.end(), left.begin(), left.end());
        }
        return heard;
    };

    const auto held = last ("loop_continuous", false);
    const auto step = std::exp2 (-700.0 / 1200.0);
    double worst = 0.0;
    for (size_t i = 0; i < held.size(); ++i)
    {
        auto at = (double) i * step;
        if (at >= frames)
            at = loopStart + std::fmod (at - loopStart, frames - loopStart);
        const auto index = (int) at;
        const auto from = (double) index / frames, to = (double) (index + 1 == frames ? loopStart : index + 1) / frames;
        worst = std::max (worst, std::abs ((double) held[i] - (from + (at - index) * (to - from))));
    }
    CHECK (worst < 1.0e-3);

    // A loop_sustain region leaves the loop when its note ends, and the file
    // is over soon after; a loop_continuous one goes on through its release.
    CHECK (last ("loop_sustain", true).back() == 0.0f);
    CHECK (last ("loop_continuous", true).back() > 0.1f);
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

//==============================================================================
TEST_CASE ("SFZ curves are lines through their points", "[sfz]")
{
    const auto velocity = curveThrough ({ { 40, 1.0f }, { 1, 0.4f } });
    CHECK (velocity[0] == 0.0f);
    CHECK (velocity[1] == 0.4f);
    CHECK_THAT (velocity[20], WithinAbs (0.4 + 0.6 * 19.0 / 39.0, 1e-5));
    CHECK (velocity[40] == 1.0f);
    CHECK (velocity[100] == 1.0f);

    CHECK_THAT (builtInCurve (1)[0], WithinAbs (-1.0, 1e-6));
    CHECK_THAT (builtInCurve (2)[127], WithinAbs (0.0, 1e-6));

    const auto instrument = parse ("<curve>curve_index=17\nv000=0\nv095=1\nv127=1\n<curve> v000=1 v127=0");
    REQUIRE (instrument.curves.count (17) == 1);
    CHECK (instrument.curves.at (17)[95] == 1.0f);
    CHECK (instrument.curves.count (18) == 1);   // no index of its own: the next
    CHECK (instrument.unsupported.isEmpty());
}

TEST_CASE ("The SFZ player plays a velocity on the region's own curve", "[sfz]")
{
    // A layer up to 40 that its author made as loud at 40 as the sample is.
    Player player ("<region> sample=e.wav key=60 hivel=40 amp_velcurve_40=1\n"
                   "<region> sample=e.wav key=62 amp_velcurve_127=1 amp_velcurve_64=0.5 amp_veltrack=50");

    CHECK_THAT (player.hit (60, 40), WithinAbs (0.5, 1e-4));
    CHECK_THAT (player.hit (60, 20), WithinAbs (0.25, 1e-4));
    CHECK_THAT (player.hit (62, 64), WithinAbs (0.5 * 0.75, 1e-4));
}

TEST_CASE ("An SFZ instrument's controls are its named controllers that do something", "[sfz]")
{
    const auto instrument = parse (R"(
        <control>
        label_cc72=Kick tune
        label_cc74=Cutoff
        label_cc21=Snares off
        set_cc72=63.5
        set_hdcc21=1
        <region> sample=a.wav key=36 tune_cc72=1200 tune_curvecc72=1 cutoff_oncc74=1200
        <region> sample=b.wav key=38 hicc21=63 ampeg_attackcc20=0.1
    )");

    REQUIRE (instrument.controls.size() == 2);   // nothing here plays a cutoff
    CHECK (instrument.controls[0].cc == 21);
    CHECK (instrument.controls[0].label == "Snares off");
    CHECK (instrument.controls[0].initial == 127.0f);
    CHECK (instrument.controls[1].cc == 72);
    CHECK (instrument.controls[1].initial == 63.5f);

    REQUIRE (instrument.regions[0].modulations.size() == 1);
    CHECK (instrument.regions[0].modulations[0].target == ModTarget::pitch);
    CHECK (instrument.regions[0].modulations[0].depth == 1200.0f);
    CHECK (instrument.regions[0].modulations[0].curve == 1);
    CHECK (instrument.regions[1].modulations[0].target == ModTarget::ampAttack);
    CHECK (instrument.unsupported == juce::StringArray { "cutoff_oncc74" });
}

TEST_CASE ("An SFZ controller moves a sounding voice, and its knob back at rest is the instrument's own", "[sfz]")
{
    Player player ("<control> set_cc105=127\n"
                   "<region> sample=e.wav key=60 amplitude_oncc105=100\n"
                   "<region> sample=e.wav key=62 volume_oncc7=-6.0206 pan_oncc10=100\n");

    CHECK_THAT (player.play ({ on (60) }), WithinAbs (0.5, 1e-4));

    // By the knob, there within the block and without a jump on the way.
    player.controller (105) = 63.5f;
    CHECK_THAT (player.play(), WithinAbs (0.25, 1e-4));

    // By a message, which holds until the knob moves again.
    CHECK_THAT (player.play ({ juce::MidiMessage::controllerEvent (1, 105, 0) }), WithinAbs (0.0, 1e-4));
    CHECK_THAT (player.play(), WithinAbs (0.0, 1e-4));
    player.controller (105) = SfzKernel::unset;
    CHECK_THAT (player.play(), WithinAbs (0.5, 1e-4));

    player.play ({ off (60) });
    player.controller (7) = 127.0f;
    CHECK_THAT (player.hit (62), WithinAbs (0.25, 1e-4));
    player.controller (10) = 127.0f;
    CHECK_THAT (player.hit (62), WithinAbs (0.0, 1e-4));
}

TEST_CASE ("A control moved under a sounding SFZ voice does not click", "[sfz]")
{
    Player player ("<region> sample=e.wav key=60 amplitude_oncc105=100");
    player.controller (105) = 127.0f;
    player.play ({ on (60) });

    player.controller (105) = 0.0f;
    std::vector<float> left (blockSize), right (blockSize);
    float* channels[] { left.data(), right.data() };
    kernels::ProcessBlock block;
    block.channels = channels;
    block.numChannels = 2;
    block.numSamples = blockSize;
    block.parameters = player.parameters;
    player.instance.process (block);

    auto most = std::abs (left[0] - 0.5f);
    for (size_t i = 1; i < left.size(); ++i)
        most = juce::jmax (most, std::abs (left[i] - left[i - 1]));
    CHECK (most < 0.004f);   // 0.5 over 5 ms
    CHECK_THAT (left.back(), WithinAbs (0.0, 1e-4));
}

TEST_CASE ("The SFZ player's own knobs leave the instrument alone at rest, and shape it otherwise", "[sfz]")
{
    Player player ("<region> sample=e.wav key=60 ampeg_release=0.05");
    auto& p = player.parameters;

    SECTION ("Velocity")
    {
        // Each hit after the last one's release is over.
        const auto hit = [&player]
        {
            const auto level = player.hit (60, 64);
            for (int i = 0; i < 12; ++i)
                player.play();
            return level;
        };

        const auto written = hit();
        CHECK_THAT (written, WithinAbs (0.5 * std::pow (64.0 / 127.0, 2.0), 1e-4));
        p[SfzKernel::velocityKnob] = 0.0f;
        CHECK_THAT (hit(), WithinAbs (0.5, 1e-4));
        p[SfzKernel::velocityKnob] = 200.0f;
        CHECK_THAT (hit(), WithinAbs (0.5 * std::pow (64.0 / 127.0, 4.0), 1e-4));
    }

    SECTION ("Attack")
    {
        p[SfzKernel::attackKnob] = 0.1f;   // 4800 samples: a block in, 256 of them
        CHECK_THAT (player.play ({ on (60) }), WithinAbs (0.5 * 255.0 / 4800.0, 1e-4));
    }

    SECTION ("Release")
    {
        // 50 ms as written: still sounding two blocks after the note-off.
        player.play ({ on (60) });
        player.play ({ off (60) });
        CHECK (player.play() > 0.3f);
        for (int i = 0; i < 12; ++i)
            player.play();

        p[SfzKernel::releaseKnob] = -100.0f;
        player.play ({ on (60) });
        CHECK_THAT (player.play ({ off (60) }), WithinAbs (0.0, 1e-6));

        p[SfzKernel::releaseKnob] = 100.0f;   // five seconds more
        player.play ({ on (60) });
        for (int i = 0; i < 20; ++i)
            player.play (i == 0 ? std::vector<juce::MidiMessage> { off (60) } : std::vector<juce::MidiMessage> {});
        CHECK (player.play() > 0.45f);
    }

    SECTION ("Tune")
    {
        // An octave up runs through the second's sample in half the time.
        p[SfzKernel::tuneKnob] = 1200.0f;
        player.play ({ on (60) });
        int blocks = 1;
        while (player.play() > 0.0f && blocks < 1000)
            ++blocks;
        CHECK (std::abs (blocks * blockSize - 24000) <= blockSize);
    }
}
