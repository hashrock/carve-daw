// An SFZ generator through the whole way a song is heard: the model's file,
// the sync's load, carve-core playing the player (natively, from the load it
// is lent, and hosted, through the port), and the export. The
// instrument is written here: a sine sample at middle C and a quieter copy
// behind a keyswitch.

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>

#include <juce_audio_formats/juce_audio_formats.h>

#include "plugins/CorePlugin.h"
#include "plugins/LiveShared.h"
#include "plugins/SfzPlugin.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
#include "sync/ModelInstances.h"

using namespace carve;

namespace
{
    constexpr double sampleRate = 48000.0;

    // A second of a sine at middle C, at `level`.
    void writeSine (const juce::File& file, float level)
    {
        juce::AudioBuffer<float> buffer (1, (int) sampleRate);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (0, i, level * (float) std::sin (juce::MathConstants<double>::twoPi * 261.6256 * i / sampleRate));

        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> out (file.createOutputStream().release());
        REQUIRE (out != nullptr);
        auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (sampleRate)
                                                                                .withNumChannels (1)
                                                                                .withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    }

    struct Instrument
    {
        juce::TemporaryFile folder { "carve-sfz-test" };
        juce::File sfz;

        Instrument()
        {
            const auto dir = folder.getFile();
            dir.createDirectory();
            dir.getChildFile ("samples").createDirectory();
            writeSine (dir.getChildFile ("samples/loud sine.wav"), 0.8f);
            writeSine (dir.getChildFile ("samples/soft.wav"), 0.1f);

            sfz = dir.getChildFile ("Test Sine.sfz");
            sfz.replaceWithText ("<control> default_path=samples\\\n"
                                 "<global> sw_lokey=c1 sw_hikey=d1 sw_default=c1 ampeg_release=0.05\n"
                                 "<group> sw_last=c1 sw_label=Loud\n"
                                 "<region> sample=loud sine.wav lokey=36 hikey=84 pitch_keycenter=60\n"
                                 "<group> sw_last=d1 sw_label=Soft\n"
                                 "<region> sample=soft.wav lokey=36 hikey=84 pitch_keycenter=60\n");
        }

        ~Instrument()  { folder.getFile().deleteRecursively(); }
    };

    // How often it crosses zero over [from, from + 0.2 s).
    int crossings (const juce::AudioBuffer<float>& audio, double from)
    {
        int count = 0;
        const auto* x = audio.getReadPointer (0);
        const auto start = (int) (from * sampleRate) + 1, end = juce::jmin (audio.getNumSamples(), start + (int) (0.2 * sampleRate));
        for (int i = start; i < end; ++i)
            if ((x[i - 1] < 0.0f) != (x[i] < 0.0f))
                ++count;
        return count;
    }

    float peakOver (const juce::AudioBuffer<float>& audio, double from, double to)
    {
        const auto start = (int) (from * sampleRate);
        return audio.getMagnitude (0, start, juce::jmin (audio.getNumSamples(), (int) (to * sampleRate)) - start);
    }
} // namespace

TEST_CASE ("An SFZ generator plays its samples at the note's pitch, and its keyswitches switch", "[sync][sfz]")
{
    Instrument instrument;

    auto song = model::Song::create ("SFZ");
    auto generator = song.addGenerator ("Sine", model::Generator::sfzType, nullptr);
    generator.setSfzFile (instrument.sfz, nullptr);
    REQUIRE (generator.getSfzFile() == instrument.sfz);

    // At 120 bpm a beat is half a second: C3 on beat 0 (the default
    // articulation), the switch to Soft (D1) on beat 2, C3 again on beat 3.
    auto pattern = generator.createPattern (nullptr, 8.0);
    pattern.addNote (0.0, 1.0, 48, 127, nullptr);
    pattern.addNote (2.0, 0.25, 26, 100, nullptr);
    pattern.addNote (3.0, 1.0, 48, 127, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
    sync::storeMadeUpPluginStates (song);

    juce::String error;
    const auto rendered = sync::renderWithCore (song, sampleRate, 3.0, error);
    INFO (error.toStdString());
    REQUIRE (rendered.has_value());
    const auto& audio = rendered->audio;

    // An octave below the sample: 130.8 Hz, so about 52 crossings in 0.2 s.
    const auto first = crossings (audio, 0.05);
    INFO ("crossings " << first);
    CHECK (std::abs (first - 52) <= 3);

    const auto loud = peakOver (audio, 0.05, 0.4);
    const auto soft = peakOver (audio, 1.55, 1.9);
    INFO ("loud " << loud << ", soft " << soft);
    CHECK (loud > 0.3f);
    CHECK (soft > 0.01f);
    CHECK (soft < loud * 0.3f);

    // The switch key itself makes no sound.
    CHECK (peakOver (audio, 1.1, 1.4) < 1.0e-4f);

    // What playback and the editor read: the Shared the sync keeps for the
    // generator, with the instrument's articulations and nothing to report.
    sync::fillLiveShared (song, nullptr, sampleRate);
    const auto key = plugins::LiveShared::instrumentKey (generator.getId());
    const auto shared = plugins::LiveShared::find<kernels::sfz::SfzKernel> (key);
    REQUIRE (shared != nullptr);
    const auto source = shared->source.get();
    REQUIRE (source != nullptr);
    REQUIRE (source->instrument != nullptr);
    REQUIRE (source->instrument->articulations.size() == 2);
    CHECK (source->instrument->articulations[1].label == "Soft");
    CHECK (plugins::LoadReport::obtain (key)->error.isEmpty());
}

TEST_CASE ("An SFZ generator plays the same to the bit natively and hosted", "[sync][sfz]")
{
    Instrument instrument;

    auto song = model::Song::create ("SFZ both ways");
    auto generator = song.addGenerator ("Sine", model::Generator::sfzType, nullptr);
    generator.setSfzFile (instrument.sfz, nullptr);
    auto pattern = generator.createPattern (nullptr, 8.0);
    pattern.addNote (0.0, 1.0, 48, 127, nullptr);
    pattern.addNote (0.5, 1.5, 55, 90, nullptr);
    pattern.addNote (2.0, 0.25, 26, 100, nullptr);
    pattern.addNote (3.0, 1.0, 60, 64, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
    sync::storeMadeUpPluginStates (song);

    auto render = [&song] (bool native)
    {
        plugins::setNativeInstruments (native);
        juce::String error;
        auto out = sync::renderWithCore (song, sampleRate, 3.0, error);
        plugins::setNativeInstruments (true);
        INFO (error.toStdString());
        REQUIRE (out.has_value());
        return std::move (out->audio);
    };

    const auto native = render (true), hosted = render (false);
    REQUIRE (native.getNumChannels() == hosted.getNumChannels());
    REQUIRE (native.getNumSamples() == hosted.getNumSamples());
    CHECK (native.getMagnitude (0, native.getNumSamples()) > 0.3f);

    int differing = 0;
    for (int ch = 0; ch < native.getNumChannels(); ++ch)
        for (int i = 0; i < native.getNumSamples(); ++i)
            if (std::bit_cast<std::uint32_t> (native.getSample (ch, i)) != std::bit_cast<std::uint32_t> (hosted.getSample (ch, i)))
                ++differing;
    CHECK (differing == 0);
}

TEST_CASE ("An SFZ generator whose file is missing plays silence and says why", "[sync][sfz]")
{
    auto song = model::Song::create ("Missing");
    auto generator = song.addGenerator ("Gone", model::Generator::sfzType, nullptr);
    generator.setSfzFile (juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("no-such-instrument.sfz"),
                          nullptr);
    auto pattern = generator.createPattern (nullptr, 4.0);
    pattern.addNote (0.0, 1.0, 60, 127, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
    sync::storeMadeUpPluginStates (song);

    juce::String error;
    const auto rendered = sync::renderWithCore (song, sampleRate, 1.0, error);
    REQUIRE (rendered.has_value());
    CHECK (rendered->audio.getMagnitude (0, rendered->audio.getNumSamples()) < 1.0e-6f);

    sync::fillLiveShared (song, nullptr, sampleRate);
    const auto report = plugins::LoadReport::obtain (plugins::LiveShared::instrumentKey (generator.getId()))->error;
    INFO (report.toStdString());
    CHECK (report.startsWith ("File not found"));
}

TEST_CASE ("An SFZ instrument's own controls are set, automated and offered by name", "[sync][sfz]")
{
    Instrument instrument;
    instrument.sfz.replaceWithText ("<control> default_path=samples\\\n"
                                    "label_cc72=Sine tune\nset_cc72=63.5\nlabel_cc105=Mic vol\nset_cc105=127\n"
                                    "<global> ampeg_release=0.05 tune_cc72=1200 tune_curvecc72=1 amplitude_oncc105=100\n"
                                    "<region> sample=loud sine.wav lokey=36 hikey=84 pitch_keycenter=60\n");

    auto song = model::Song::create ("Controls");
    auto generator = song.addGenerator ("Sine", model::Generator::sfzType, nullptr);
    juce::UndoManager um;
    generator.setSfzFile (instrument.sfz, &um);
    auto pattern = generator.createPattern (nullptr, 8.0);
    pattern.addNote (0.0, 1.0, 48, 127, nullptr);
    pattern.addNote (2.0, 1.0, 48, 127, nullptr);
    song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
    sync::storeMadeUpPluginStates (song);

    auto knobs = generator.getInternalState (plugins::SfzPlugin::xmlTypeName);
    REQUIRE (knobs.isValid());

    auto render = [&song] (bool native)
    {
        plugins::setNativeInstruments (native);
        juce::String error;
        auto out = sync::renderWithCore (song, sampleRate, 2.0, error);
        plugins::setNativeInstruments (true);
        INFO (error.toStdString());
        REQUIRE (out.has_value());
        return std::move (out->audio);
    };
    auto sameBothWays = [&render]
    {
        auto native = render (true);   // not const: moved out, not copied
        const auto hosted = render (false);
        int differing = 0;
        for (int ch = 0; ch < native.getNumChannels(); ++ch)
            for (int i = 0; i < native.getNumSamples(); ++i)
                if (std::bit_cast<std::uint32_t> (native.getSample (ch, i)) != std::bit_cast<std::uint32_t> (hosted.getSample (ch, i)))
                    ++differing;
        CHECK (differing == 0);
        return native;
    };

    // Untouched: where the instrument starts them, in tune and full up.
    const auto asWritten = sameBothWays();
    CHECK (std::abs (crossings (asWritten, 0.05) - 52) <= 2);
    const auto full = peakOver (asWritten, 0.05, 0.4);
    CHECK (full > 0.3f);

    // The knob an octave up, and the other one drawn down between the notes.
    knobs.setProperty ("cc72", 127.0f, &um);
    auto lane = generator.addAutomationLane (model::AutomationLane::instrumentTarget, "cc105", nullptr);
    lane.addPoint (0.0, 127.0f, nullptr);
    lane.addPoint (1.5, 127.0f, nullptr);
    lane.addPoint (1.9, 12.7f, nullptr);
    const auto moved = sameBothWays();
    CHECK (std::abs (crossings (moved, 0.05) - 105) <= 3);
    CHECK (std::abs (peakOver (moved, 0.05, 0.4) - full) < 0.01f);
    CHECK (std::abs (peakOver (moved, 1.1, 1.4) - full * 0.1f) < 0.01f);

    // The automation menu: the instrument's names, and no other controller.
    sync::fillLiveShared (song, nullptr, sampleRate);
    juce::StringArray names;
    for (const auto& p : sync::automatableParametersOf (song, generator, {}))
        names.add (p.name);
    INFO (names.joinIntoString (", ").toStdString());
    CHECK (names.size() == 7);
    CHECK (names.contains ("Sine tune"));
    CHECK (names.contains ("Mic vol"));

    // Another instrument: its controllers mean something else, so where this
    // one's were goes, the knobs any instrument has stay, and an undo brings
    // it all back. The curve stays, and can still be found.
    knobs.setProperty ("release", 20.0f, &um);
    um.beginNewTransaction();
    generator.setSfzFile (instrument.sfz.getSiblingFile ("Other.sfz"), &um);
    CHECK_FALSE (knobs.hasProperty ("cc72"));
    CHECK (knobs.hasProperty ("release"));
    sync::fillLiveShared (song, nullptr, sampleRate);
    names.clear();
    for (const auto& p : sync::automatableParametersOf (song, generator, {}))
        names.add (p.name);
    CHECK (names.contains ("CC 105"));
    CHECK_FALSE (names.contains ("Sine tune"));
    um.undo();
    CHECK ((float) knobs["cc72"] == 127.0f);
    CHECK (generator.getSfzFile() == instrument.sfz);
}
