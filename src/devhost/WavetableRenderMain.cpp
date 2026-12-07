// carve-wavetable-render: the Wavetable synth's kernel, rendered to a WAV
// from the command line, with neither the engine nor a GUI built. For working
// on the sound: edit src/kernels/wavetable, rebuild this (seconds), listen,
// compare. See docs/kernels.md.
//
//   carve-wavetable-render [options] -o out.wav
//
//   --state <file.xml>      the synth's state: a <PLUGIN type="carveWavetable">
//                           out of a song, or what carve-wavetable-host saves
//   --set <id>=<value>      a parameter (by its id, in its own units: cutoff=800)
//                           or a choice property (filterType=1), over the state
//   --note <n>:<at>:<len>[:<vel>]
//                           a note: MIDI number, start and length in seconds,
//                           velocity 1..127 (100). Repeatable. Without any, a
//                           chord and a short line.
//   --midi <file.mid>       the notes of a MIDI file's every track instead
//   --bpm <n>               for the synced LFOs (120)
//   --rate <hz>             sample rate (48000)
//   --tail <seconds>        after the last note ends (1.5)
//   --list-params           the parameters: id, range, default
//   --list-tables           the factory tables
//
// Prints the peak, the RMS and how much faster than real time it rendered;
// exits 1 if the output is silent or not finite, so a script can check.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>

#include <juce_audio_formats/juce_audio_formats.h>

#include "kernels/wavetable/WavetableEngine.h"
#include "kernels/wavetable/WavetableParams.h"

namespace wt = carve::kernels::wt;

namespace
{
    struct Note
    {
        int number;
        double start, length;
        int velocity = 100;
    };

    int fail (const juce::String& message)
    {
        std::cerr << "carve-wavetable-render: " << message << "\n";
        return 2;
    }

    std::vector<Note> defaultPhrase()
    {
        // A minor chord held, then a line over it: sustain, release, and the
        // unison and filter moving with pitch, in four seconds.
        std::vector<Note> notes { { 48, 0.0, 2.0, 90 }, { 55, 0.0, 2.0, 90 }, { 63, 0.0, 2.0, 90 } };
        const int line[] { 60, 63, 67, 70, 72, 70, 67, 63 };

        for (int i = 0; i < 8; ++i)
            notes.push_back ({ line[i], 2.0 + 0.25 * i, 0.22, 70 + 6 * (i % 4) });

        return notes;
    }

    bool parseNote (const juce::String& text, Note& note)
    {
        const auto parts = juce::StringArray::fromTokens (text, ":", {});

        if (parts.size() < 3)
            return false;

        note.number = parts[0].getIntValue();
        note.start = parts[1].getDoubleValue();
        note.length = parts[2].getDoubleValue();
        note.velocity = parts.size() > 3 ? parts[3].getIntValue() : 100;
        return juce::isPositiveAndBelow (note.number, 128) && note.length > 0.0;
    }

    bool readMidiFile (const juce::File& file, std::vector<Note>& notes)
    {
        juce::FileInputStream in (file);
        juce::MidiFile midi;

        if (! in.openedOk() || ! midi.readFrom (in))
            return false;

        midi.convertTimestampTicksToSeconds();

        for (int t = 0; t < midi.getNumTracks(); ++t)
        {
            juce::MidiMessageSequence seq (*midi.getTrack (t));
            seq.updateMatchedPairs();

            for (auto* e : seq)
                if (e->message.isNoteOn() && e->noteOffObject != nullptr)
                    notes.push_back ({ e->message.getNoteNumber(), e->message.getTimeStamp(),
                                       e->noteOffObject->message.getTimeStamp() - e->message.getTimeStamp(),
                                       (int) e->message.getVelocity() });
        }

        return true;
    }

    void listParams()
    {
        for (int p = 0; p < wt::numParams; ++p)
        {
            const auto& d = wt::getParamDef ((wt::Param) p);
            std::printf ("%-12s %-16s %9g .. %-9g default %s\n", d.id, d.name, d.minimum, d.maximum,
                         wt::paramValueToText (d.unit, d.defaultValue).toRawUTF8());
        }
    }

    void listTables()
    {
        for (int i = 0; i < wt::getNumFactoryTables(); ++i)
            std::printf ("%3d  %-12s %s\n", i, wt::getFactoryTableCategory (i).toRawUTF8(), wt::getFactoryTableName (i).toRawUTF8());
    }
} // namespace

int main (int argc, char** argv)
{
    juce::StringArray args;

    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));

    juce::ValueTree state ("PLUGIN");
    state.setProperty ("type", "carveWavetable", nullptr);

    std::vector<Note> notes;
    juce::File output;
    double sampleRate = 48000.0, bpm = 120.0, tail = 1.5;

    for (int i = 0; i < args.size(); ++i)
    {
        const auto& a = args[i];
        auto next = [&]() -> juce::String { return i + 1 < args.size() ? args[++i] : juce::String(); };

        if (a == "--list-params")       { listParams(); return 0; }
        if (a == "--list-tables")       { listTables(); return 0; }

        if (a == "-o" || a == "--output")
        {
            output = juce::File::getCurrentWorkingDirectory().getChildFile (next());
        }
        else if (a == "--state")
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (next());
            auto xml = juce::parseXML (file);

            if (xml == nullptr)
                return fail ("could not read " + file.getFullPathName() + " as XML");

            state = juce::ValueTree::fromXml (*xml);
        }
        else if (a == "--set")
        {
            const auto setting = next();
            const auto id = setting.upToFirstOccurrenceOf ("=", false, false).trim();
            const auto value = setting.fromFirstOccurrenceOf ("=", false, false).trim();

            if (id.isEmpty() || value.isEmpty())
                return fail ("--set wants <id>=<value>, not " + setting.quoted());

            state.setProperty (id, value.containsOnly ("0123456789.-+e") ? juce::var (value.getDoubleValue()) : juce::var (value), nullptr);
        }
        else if (a == "--note")
        {
            Note note {};

            if (! parseNote (next(), note))
                return fail ("--note wants <number>:<start>:<length>[:<velocity>]");

            notes.push_back (note);
        }
        else if (a == "--midi")
        {
            const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (next());

            if (! readMidiFile (file, notes))
                return fail ("could not read " + file.getFullPathName() + " as MIDI");
        }
        else if (a == "--bpm")   bpm = juce::jmax (1.0, next().getDoubleValue());
        else if (a == "--rate")  sampleRate = juce::jlimit (8000.0, 384000.0, next().getDoubleValue());
        else if (a == "--tail")  tail = juce::jmax (0.0, next().getDoubleValue());
        else if (a == "-h" || a == "--help")
        {
            std::cout << "carve-wavetable-render [--state f.xml] [--set id=v] [--note n:at:len[:vel]] [--midi f.mid]\n"
                         "                      [--bpm n] [--rate hz] [--tail s] -o out.wav\n"
                         "carve-wavetable-render --list-params | --list-tables\n";
            return 0;
        }
        else
            return fail ("unknown option " + a.quoted() + " (--help)");
    }

    if (output == juce::File())
        return fail ("no output file (-o out.wav)");

    if (notes.empty())
        notes = defaultPhrase();

    double end = 0.0;

    for (const auto& n : notes)
        end = std::max (end, n.start + n.length);

    const auto totalSamples = (int) std::ceil ((end + tail) * sampleRate);

    // Every event at its sample, the offs ahead of the ons at the same one.
    juce::MidiBuffer events;

    for (const auto& n : notes)
    {
        events.addEvent (juce::MidiMessage::noteOn (1, n.number, (juce::uint8) juce::jlimit (1, 127, n.velocity)),
                         (int) std::lround (n.start * sampleRate));
        events.addEvent (juce::MidiMessage::noteOff (1, n.number),
                         (int) std::lround ((n.start + n.length) * sampleRate));
    }

    const auto tableA = wt::loadTable (state, 0), tableB = wt::loadTable (state, 1);

    wt::Engine engine;
    engine.prepare (sampleRate);
    engine.setTables (tableA.get(), tableB.get());
    engine.setSettings (wt::makeSettings (wt::readParamValues (state), wt::readChoices (state), bpm));

    juce::AudioBuffer<float> audio (2, totalSamples);
    constexpr int blockSize = 256;
    const auto started = std::chrono::steady_clock::now();

    for (int pos = 0; pos < totalSamples; pos += blockSize)
    {
        const int n = std::min (blockSize, totalSamples - pos);
        juce::MidiBuffer block;
        block.addEvents (events, pos, n, -pos);
        engine.render (audio.getWritePointer (0, pos), audio.getWritePointer (1, pos), n, block);
    }

    const double seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();

    float peak = 0.0f;
    double sum = 0.0;
    bool finite = true;

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < totalSamples; ++i)
        {
            const float x = audio.getSample (ch, i);
            finite = finite && std::isfinite (x);
            peak = std::max (peak, std::abs (x));
            sum += (double) x * x;
        }

    const double rms = std::sqrt (sum / (2.0 * totalSamples));

    output.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (output.createOutputStream());

    if (stream == nullptr)
        return fail ("could not write " + output.getFullPathName());

    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                    .withSampleRate (sampleRate)
                                                    .withNumChannels (2)
                                                    .withBitsPerSample (24));

    if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (audio, 0, totalSamples))
        return fail ("could not write " + output.getFullPathName());

    writer.reset();

    const auto db = [] (double g) { return g > 0.0 ? 20.0 * std::log10 (g) : -HUGE_VAL; };
    std::printf ("%s: %.2f s, peak %.1f dBFS, RMS %.1f dBFS, rendered %.0fx real time (tables: %s / %s)\n",
                 output.getFileName().toRawUTF8(), totalSamples / sampleRate, db (peak), db (rms),
                 seconds > 0.0 ? (totalSamples / sampleRate) / seconds : 0.0,
                 tableA->name.toRawUTF8(), tableB->name.toRawUTF8());

    if (! finite || peak <= 0.0f)
    {
        std::fprintf (stderr, "carve-wavetable-render: the output is %s\n", finite ? "silent" : "not finite");
        return 1;
    }

    return 0;
}
