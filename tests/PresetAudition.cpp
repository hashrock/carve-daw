#include "PresetAudition.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "model/LegacyInstruments.h"
#include "plugins/FactoryPresets.h"
#include "plugins/EffectTargets.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"

namespace carve::test
{

namespace
{
    enum class Phrase { drums, kick, bass, keys, lead, voice };

    struct Instrument
    {
        const char* label;
        const char* generatorType;
        const char* pluginType;
        Phrase phrase;
    };

    const Instrument instruments[]
    {
        { "Slate",          model::Generator::synthType,         plugins::SlatePlugin::xmlTypeName,           Phrase::keys },
        { "Drum Synth",     model::Generator::drumSynthType,     plugins::DrumSynthPlugin::xmlTypeName,      Phrase::drums },
        { "Kick Designer",  model::Generator::gabberKickType,    plugins::GabberKickPlugin::xmlTypeName,     Phrase::kick },
        { "Acoustic Drums", model::Generator::acousticDrumsType, plugins::AcousticDrumsPlugin::xmlTypeName,  Phrase::drums },
        { "Electric Bass",  model::Generator::electricBassType,  plugins::ElectricBassPlugin::xmlTypeName,   Phrase::bass },
        { "Modelled Bass",  model::Generator::bassModelType,     plugins::BassModelPlugin::xmlTypeName,      Phrase::bass },
        { "Piano",          model::Generator::pianoType,         plugins::PianoPlugin::xmlTypeName,          Phrase::keys },
        { "Wavetable",      model::Generator::wavetableType,     plugins::WavetablePlugin::xmlTypeName,      Phrase::keys },
        { "Modelled Voice", model::Generator::vocalModelType,    plugins::VocalModelPlugin::xmlTypeName,     Phrase::voice },
    };

    // Slate and Wavetable are instruments with every role; their presets say
    // which by name ("Bass: Reese").
    Phrase phraseFor (const Instrument& instrument, const juce::String& presetName)
    {
        if (instrument.phrase != Phrase::keys
             || (juce::String (instrument.label) != "Slate" && juce::String (instrument.label) != "Wavetable"))
            return instrument.phrase;

        if (presetName.containsIgnoreCase ("Bass"))
            return Phrase::bass;

        if (presetName.containsIgnoreCase ("Lead") || presetName.startsWith ("Pluck"))
            return Phrase::lead;

        return Phrase::keys;
    }

    // Two bars at 110 bpm, and a downbeat after them so a tail is heard.
    constexpr double phraseTempo = 110.0, phraseBeats = 9.0;

    model::Pattern writePhrase (model::Generator& generator, Phrase phrase)
    {
        auto pattern = generator.addPattern ("Audition", phraseBeats, nullptr);

        auto note = [&pattern] (double start, double length, int pitch, int velocity)
        {
            return pattern.addNote (start, length, pitch, velocity, nullptr);
        };

        switch (phrase)
        {
            case Phrase::drums:
                for (int bar = 0; bar < 2; ++bar)
                {
                    const double b = bar * 4.0;

                    for (double k : { 0.0, 1.5, 2.0 })
                        note (b + k, 0.25, 36, k == 0.0 ? 120 : 100);

                    note (b + 1.0, 0.25, 38, 112);
                    note (b + 3.0, 0.25, 38, bar == 0 ? 116 : 90);

                    for (int e = 0; e < 8; ++e)
                        if (! (bar == 0 && e == 7))
                            note (b + e * 0.5, 0.25, 42, e % 2 == 0 ? 96 : 70);
                }

                note (3.5, 0.5, 46, 100);
                // A fill into the downbeat.
                note (7.25, 0.25, 50, 100);
                note (7.5, 0.25, 48, 105);
                note (7.75, 0.25, 45, 110);
                note (8.0, 0.25, 36, 124);
                note (8.0, 0.25, 49, 115);
                break;

            case Phrase::kick:
                for (int beat = 0; beat <= 8; ++beat)
                    note (beat, 0.5, 36, 120);
                break;

            case Phrase::bass:
            {
                const struct { double start, length; int pitch, velocity; } line[] = {
                    { 0.0, 0.9, 33, 115 }, { 1.0, 0.4, 33, 90 }, { 1.5, 0.4, 40, 100 }, { 2.0, 0.9, 43, 105 },
                    { 3.0, 0.45, 45, 100 }, { 3.5, 0.45, 43, 95 },
                    { 4.0, 0.9, 38, 115 }, { 5.0, 0.4, 38, 90 }, { 5.5, 0.4, 45, 100 }, { 6.0, 0.9, 41, 105 },
                    { 7.0, 0.9, 40, 110 }, { 8.0, 0.9, 33, 120 },
                };

                for (const auto& n : line)
                    note (n.start, n.length, n.pitch, n.velocity);
                break;
            }

            case Phrase::keys:
                for (int pitch : { 45, 57, 60, 64 })
                    note (0.0, 3.8, pitch, 88);
                for (int pitch : { 41, 57, 60, 65 })
                    note (4.0, 3.8, pitch, 88);
                for (int pitch : { 45, 57, 60, 64, 69 })
                    note (8.0, 1.0, pitch, 96);
                for (const auto [start, pitch] : { std::pair { 0.0, 76 }, { 1.0, 74 }, { 2.0, 72 }, { 3.0, 71 },
                                                   { 4.0, 72 }, { 5.0, 69 }, { 6.0, 72 }, { 7.0, 77 } })
                    note (start, 0.9, pitch, 100);
                break;

            case Phrase::lead:
            {
                const struct { double start, length; int pitch; } melody[] = {
                    { 0.0, 0.45, 69 }, { 0.5, 0.45, 72 }, { 1.0, 0.9,  76 },
                    { 2.0, 0.45, 74 }, { 2.5, 0.45, 72 }, { 3.0, 0.9,  69 },
                    { 4.0, 0.45, 65 }, { 4.5, 0.45, 69 }, { 5.0, 0.9,  72 },
                    { 6.0, 2.8,  71 },
                };

                for (const auto& n : melody)
                    note (n.start, n.length, n.pitch, 104);
                break;
            }

            case Phrase::voice:
            {
                // さくら さくら やよいの そらは
                const struct { double start, length; int pitch; const char* lyric; } song[] = {
                    { 0.0, 0.9, 69, "\xe3\x81\x95" }, { 1.0, 0.9, 69, "\xe3\x81\x8f" }, { 2.0, 1.9, 71, "\xe3\x82\x89" },
                    { 4.0, 0.9, 69, "\xe3\x81\x95" }, { 5.0, 0.9, 69, "\xe3\x81\x8f" }, { 6.0, 1.9, 71, "\xe3\x82\x89" },
                    { 8.0, 0.9, 69, "\xe3\x82\x84" },
                };

                for (const auto& n : song)
                    note (n.start, n.length, n.pitch, 100).setLyric (juce::CharPointer_UTF8 (n.lyric), nullptr);
                break;
            }
        }

        return pattern;
    }

    struct Measured
    {
        double seconds = 0.0, peakDb = -200.0, rmsDb = -200.0, lowDb = -200.0;
        bool valid = false;
    };

    double toDb (double gain)  { return gain > 0.0 ? 20.0 * std::log10 (gain) : -200.0; }

    Measured measure (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        Measured m;

        if (reader == nullptr)
            return m;

        const int length = (int) reader->lengthInSamples;
        const int channels = (int) reader->numChannels;
        juce::AudioBuffer<float> buffer (channels, length);
        reader->read (&buffer, 0, length, 0, true, true);

        const double fs = reader->sampleRate;
        m.seconds = length / fs;
        m.valid = true;

        // Mono sum, and the same through a 2nd-order low pass at 200 Hz.
        std::vector<double> mono ((size_t) length), low ((size_t) length);
        double peak = 0.0;

        for (int i = 0; i < length; ++i)
        {
            double sum = 0.0;

            for (int c = 0; c < channels; ++c)
            {
                const auto x = (double) buffer.getSample (c, i);
                peak = std::max (peak, std::abs (x));
                sum += x;
            }

            mono[(size_t) i] = sum / channels;
        }

        {
            const auto coeffs = juce::IIRCoefficients::makeLowPass (fs, 200.0);
            juce::IIRFilter filter;
            filter.setCoefficients (coeffs);

            for (int i = 0; i < length; ++i)
                low[(size_t) i] = filter.processSingleSampleRaw ((float) mono[(size_t) i]);
        }

        // The loudest 400 ms, in 100 ms steps.
        const int window = (int) (0.4 * fs), hop = (int) (0.1 * fs);
        double bestRms = 0.0, lowAtBest = 0.0;

        for (int start = 0; start + window <= length; start += hop)
        {
            double all = 0.0, bass = 0.0;

            for (int i = start; i < start + window; ++i)
            {
                all += mono[(size_t) i] * mono[(size_t) i];
                bass += low[(size_t) i] * low[(size_t) i];
            }

            if (all > bestRms)
            {
                bestRms = all;
                lowAtBest = bass;
            }
        }

        m.peakDb = toDb (peak);
        m.rmsDb = toDb (std::sqrt (bestRms / std::max (1, window)));
        m.lowDb = bestRms > 0.0 ? 10.0 * std::log10 (std::max (1.0e-20, lowAtBest / bestRms)) : -200.0;
        return m;
    }

    // The plugin's tree with a preset applied, as a song would store it: a
    // new instrument's tree, the preset applied through what its window
    // edits it with.
    juce::ValueTree capturePreset (const char* pluginType, int index)
    {
        auto state = sync::newInstrumentState (pluginType);
        plugins::EffectTarget target ({ {}, state, nullptr });

        if (! plugins::presets::applyFactoryPreset (target, index))
            return {};

        return state;
    }

    juce::String fixed (double v, int decimals)  { return v <= -199.0 ? juce::String ("-inf") : juce::String (v, decimals); }

    // A state file as --state takes it: a preset file (<CARVEPRESET> around
    // the plugin's tree) or the <PLUGIN> element itself. Invalid if neither.
    juce::ValueTree readStateAsSaved (const juce::File& file, juce::String& name)
    {
        auto xml = juce::parseXML (file);

        if (xml == nullptr)
            return {};

        name = file.getFileNameWithoutExtension();

        if (xml->hasTagName ("CARVEPRESET"))
        {
            name = xml->getStringAttribute ("name", name);

            if (auto* plugin = xml->getChildByName (juce::String ("PLUGIN")))
                return juce::ValueTree::fromXml (*plugin);

            return {};
        }

        return xml->hasTagName (juce::String ("PLUGIN")) ? juce::ValueTree::fromXml (*xml) : juce::ValueTree();
    }

    // An instrument since replaced (4OSC) comes as what a song load makes of it.
    juce::ValueTree readState (const juce::File& file, juce::String& name)
    {
        return model::upgradeLegacyInstrumentState (readStateAsSaved (file, name));
    }

    // One preset to play: a factory one, or a state from a file.
    struct Entry
    {
        const Instrument* instrument = nullptr;
        int number = 0;           // 1-based, in its instrument's list (or the file's place on the command line)
        juce::String name;
        juce::ValueTree state;
        juce::StringArray notes;
    };

    struct Result
    {
        Entry entry;
        juce::File file;
        Measured measured;
        double cpu = 0.0;
    };

    //==============================================================================
    // How two renders of the same preset compare.
    struct Comparison
    {
        enum class Kind { same, changed, added, gone };

        Kind kind = Kind::added;
        double differenceDb = -200.0;   // the largest sample of new - old, dBFS
        double peakDb = 0.0, rmsDb = 0.0, lowDb = 0.0, cpu = 0.0;   // new - old
        juce::String oldFile;            // relative to the new folder, for the player
    };

    double largestDifference (const juce::File& a, const juce::File& b)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> ra (formats.createReaderFor (a)), rb (formats.createReaderFor (b));

        if (ra == nullptr || rb == nullptr)
            return 0.0;

        const int channels = (int) std::max (ra->numChannels, rb->numChannels);
        const auto length = (int) std::max (ra->lengthInSamples, rb->lengthInSamples);
        juce::AudioBuffer<float> x (channels, length), y (channels, length);
        x.clear();
        y.clear();
        ra->read (&x, 0, (int) ra->lengthInSamples, 0, true, true);
        rb->read (&y, 0, (int) rb->lengthInSamples, 0, true, true);

        double worst = 0.0;

        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < length; ++i)
                worst = std::max (worst, (double) std::abs (x.getSample (c, i) - y.getSample (c, i)));

        return toDb (worst);
    }

    juce::var toJson (const Result& r)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("instrument", r.entry.instrument->label);
        o->setProperty ("number", r.entry.number);
        o->setProperty ("preset", r.entry.name);
        o->setProperty ("file", r.file.getFileName());
        o->setProperty ("peakDb", r.measured.peakDb);
        o->setProperty ("rmsDb", r.measured.rmsDb);
        o->setProperty ("lowDb", r.measured.lowDb);
        o->setProperty ("cpuPercent", r.cpu);
        o->setProperty ("notes", r.entry.notes.joinIntoString ("; "));
        return juce::var (o);
    }

    // Against an earlier run's folder (its presets.json and WAVs), by file name.
    std::vector<Comparison> compare (const std::vector<Result>& results, const juce::File& folder, const juce::File& earlier,
                                     juce::StringArray& gone)
    {
        std::map<juce::String, juce::var> before;
        const auto json = juce::JSON::parse (earlier.getChildFile ("presets.json"));

        if (auto* list = json.getArray())
            for (const auto& item : *list)
                before[item["file"].toString()] = item;

        std::vector<Comparison> out;

        for (const auto& r : results)
        {
            Comparison c;
            const auto old = earlier.getChildFile (r.file.getFileName());
            const auto found = before.find (r.file.getFileName());

            if (! old.existsAsFile())
            {
                out.push_back (c);
                continue;
            }

            c.oldFile = old.getRelativePathFrom (folder);

            if (r.file.hasIdenticalContentTo (old))
            {
                c.kind = Comparison::Kind::same;
            }
            else
            {
                c.kind = Comparison::Kind::changed;
                c.differenceDb = largestDifference (r.file, old);
            }

            if (found != before.end())
            {
                const auto& b = found->second;
                c.peakDb = r.measured.peakDb - (double) b["peakDb"];
                c.rmsDb = r.measured.rmsDb - (double) b["rmsDb"];
                c.lowDb = r.measured.lowDb - (double) b["lowDb"];
                c.cpu = r.cpu - (double) b["cpuPercent"];
                before.erase (found);
            }

            out.push_back (c);
        }

        for (const auto& [file, item] : before)
            gone.add (item["instrument"].toString() + " " + item["preset"].toString() + " (" + file + ")");

        return out;
    }

    juce::String signedText (double v, int decimals)  { return (v > 0.0 ? "+" : "") + juce::String (v, decimals); }

    //==============================================================================
    juce::String html (const std::vector<Result>& results, const std::vector<Comparison>& comparisons,
                       const juce::StringArray& gone, const juce::File& earlier)
    {
        const bool comparing = ! comparisons.empty();
        auto e = [] (const juce::String& t)
        {
            return t.replace ("&", "&amp;").replace ("<", "&lt;").replace (">", "&gt;").replace ("\"", "&quot;");
        };

        juce::String h;
        h << "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Preset audition</title><style>\n"
          << "body{font:13px -apple-system,system-ui,sans-serif;background:#1b1b20;color:#d8d8e0;margin:16px}\n"
          << "table{border-collapse:collapse}td,th{padding:3px 8px;border-bottom:1px solid #2c2c33;text-align:right;white-space:nowrap}\n"
          << "td.l,th.l{text-align:left}th{color:#8a8a94;font-weight:normal;position:sticky;top:0;background:#1b1b20}\n"
          << "tr.changed td{background:#2e2a1c}tr.added td{background:#1c2a2e}.warn{color:#e06a5a}.dim{color:#6c6c76}\n"
          << "audio{height:24px;width:220px;vertical-align:middle}.up{color:#e0a24f}.down{color:#6fc3ef}\n"
          << "</style></head><body>\n";

        int same = 0, changed = 0, added = 0;

        for (const auto& c : comparisons)
            (c.kind == Comparison::Kind::same ? same : c.kind == Comparison::Kind::changed ? changed : added)++;

        h << "<h2>Preset audition</h2>\n";

        if (comparing)
        {
            h << "<p>Against <code>" << e (earlier.getFullPathName()) << "</code>: "
              << changed << " changed, " << same << " the same byte for byte, " << added << " new, " << gone.size() << " gone. "
              << "<label><input type=checkbox id=only onchange=\"document.body.classList.toggle('only',this.checked)\"> changed and new only</label></p>\n"
              << "<style>body.only tr.same{display:none}</style>\n";

            if (! gone.isEmpty())
                h << "<p class=warn>Gone: " << e (gone.joinIntoString (", ")) << "</p>\n";
        }

        h << "<table><tr><th class=l>Instrument</th><th>#</th><th class=l>Preset</th><th>Peak</th><th>RMS 400 ms</th><th>Low &lt;200 Hz</th><th>CPU %</th>";

        if (comparing)
            h << "<th class=l>vs before</th><th>Diff peak</th><th>&Delta;Peak</th><th>&Delta;RMS</th><th>&Delta;Low</th><th class=l>Before</th>";

        h << "<th class=l>Now</th><th class=l>Notes</th></tr>\n";

        auto delta = [] (double v)
        {
            if (std::abs (v) < 0.05)
                return juce::String ("<span class=dim>0.0</span>");

            return "<span class=" + juce::String (v > 0.0 ? "up" : "down") + ">" + signedText (v, 1) + "</span>";
        };

        for (size_t i = 0; i < results.size(); ++i)
        {
            const auto& r = results[i];
            const Comparison* c = comparing ? &comparisons[i] : nullptr;
            const juce::String kind = c == nullptr ? "" : c->kind == Comparison::Kind::same ? "same" : c->kind == Comparison::Kind::changed ? "changed" : "added";

            h << "<tr class=" << kind << "><td class=l>" << e (r.entry.instrument->label) << "</td><td>" << r.entry.number
              << "</td><td class=l>" << e (r.entry.name) << "</td><td>" << fixed (r.measured.peakDb, 1) << "</td><td>"
              << fixed (r.measured.rmsDb, 1) << "</td><td>" << fixed (r.measured.lowDb, 1) << "</td><td>" << juce::String (r.cpu, 1) << "</td>";

            if (c != nullptr)
            {
                h << "<td class=l>" << kind << "</td>";

                if (c->kind == Comparison::Kind::added)
                    h << "<td></td><td></td><td></td><td></td><td></td>";
                else
                    h << "<td>" << (c->kind == Comparison::Kind::changed ? fixed (c->differenceDb, 1) : juce::String ("<span class=dim>-</span>"))
                      << "</td><td>" << delta (c->peakDb) << "</td><td>" << delta (c->rmsDb) << "</td><td>" << delta (c->lowDb)
                      << "</td><td class=l><audio controls preload=none src=\"" << e (juce::URL::addEscapeChars (c->oldFile, false))
                      << "\"></audio></td>";
            }

            h << "<td class=l><audio controls preload=none src=\"" << e (juce::URL::addEscapeChars (r.file.getFileName(), false))
              << "\"></audio></td><td class=\"l warn\">" << e (r.entry.notes.joinIntoString ("; ")) << "</td></tr>\n";
        }

        h << "</table></body></html>\n";
        return h;
    }
} // namespace

int runPresetAudition (RenderSong render, const juce::File& folder, const AuditionOptions& options)
{
    folder.createDirectory();

    //==============================================================================
    // What to play: the factory presets, or the states given.
    std::vector<Entry> entries;

    if (options.states.isEmpty())
    {
        for (const auto& instrument : instruments)
        {
            auto state = sync::newInstrumentState (instrument.pluginType);
            plugins::EffectTarget plugin ({ {}, state, nullptr });
            const auto names = plugins::presets::getFactoryPresetNames (juce::String (instrument.pluginType));

            for (int i = 0; i < names.size(); ++i)
            {
                if (options.filter.isNotEmpty() && ! juce::String (instrument.label).containsIgnoreCase (options.filter)
                     && ! names[i].containsIgnoreCase (options.filter))
                    continue;

                Entry entry { &instrument, i + 1, names[i], {}, {} };

                // The preset bar's tick: applied, it should read as itself.
                plugins::presets::applyFactoryPreset (plugin, i);

                if (plugins::presets::findMatchingFactoryPreset (plugin) != i)
                    entry.notes.add ("not recognised after loading");

                entry.state = capturePreset (instrument.pluginType, i);
                entries.push_back (std::move (entry));
            }
        }
    }
    else
    {
        int number = 0;

        for (const auto& file : options.states)
        {
            ++number;
            juce::String name;
            auto state = readState (file, name);
            const auto type = state["type"].toString();
            const Instrument* instrument = nullptr;

            for (const auto& candidate : instruments)
                if (type == candidate.pluginType)
                    instrument = &candidate;

            if (! state.isValid() || instrument == nullptr)
            {
                std::fprintf (stderr, "%s: not the state of a built-in instrument (a <PLUGIN type=...> or a .carvepreset)\n",
                              file.getFullPathName().toRawUTF8());
                return 1;
            }

            state.removeProperty ("id", nullptr);
            state.removeProperty (plugins::effectIdProperty, nullptr);
            entries.push_back ({ instrument, number, name, state, {} });
        }
    }

    //==============================================================================
    std::vector<Result> results;
    int problems = 0;

    std::printf ("%-15s %3s  %-32s %7s %7s %7s %7s  %s\n", "instrument", "#", "preset", "peak", "rms", "low", "cpu%", "note");

    for (auto& entry : entries)
    {
        const auto& instrument = *entry.instrument;

        auto song = model::Song::create (juce::String (instrument.label) + " - " + entry.name);
        song.setTempo (phraseTempo, nullptr);
        auto generator = song.addGenerator (instrument.label, instrument.generatorType, nullptr);
        generator.setInternalState (entry.state, nullptr);
        song.getPlaylist().addClip (generator, writePhrase (generator, phraseFor (instrument, entry.name)), 0.0, nullptr);

        const auto file = folder.getChildFile (juce::File::createLegalFileName (juce::String (instrument.label) + " "
                                                                                 + juce::String (entry.number).paddedLeft ('0', 2)
                                                                                 + " " + entry.name) + ".wav");

        const auto started = std::chrono::steady_clock::now();
        const bool rendered = render (song, file, 44100.0);
        const auto elapsed = std::chrono::duration<double> (std::chrono::steady_clock::now() - started).count();

        Result r { entry, file, rendered ? measure (file) : Measured {}, 0.0 };
        r.cpu = r.measured.seconds > 0.0 ? 100.0 * elapsed / r.measured.seconds : 0.0;

        if (! r.measured.valid)
            r.entry.notes.add ("render failed");
        else if (r.measured.rmsDb < -40.0)
            r.entry.notes.add ("near silent");
        else if (r.measured.peakDb > -0.1)
            r.entry.notes.add ("clips");

        if (r.entry.notes.size() > 0)
            ++problems;

        std::printf ("%-15s %3d  %-32s %7s %7s %7s %7.1f  %s\n", instrument.label, entry.number,
                     entry.name.substring (0, 32).toRawUTF8(), fixed (r.measured.peakDb, 1).toRawUTF8(),
                     fixed (r.measured.rmsDb, 1).toRawUTF8(), fixed (r.measured.lowDb, 1).toRawUTF8(), r.cpu,
                     r.entry.notes.joinIntoString ("; ").toRawUTF8());
        std::fflush (stdout);

        results.push_back (std::move (r));
    }

    //==============================================================================
    juce::String markdown;
    markdown << "| Instrument | # | Preset | Peak dBFS | RMS dBFS (400 ms max) | Low <200 Hz (dB of total) | CPU (% of real time) | File |\n"
             << "|---|---|---|---|---|---|---|---|\n";

    juce::Array<juce::var> json;

    for (const auto& r : results)
    {
        markdown << "| " << r.entry.instrument->label << " | " << r.entry.number << " | " << r.entry.name
                 << " | " << fixed (r.measured.peakDb, 1) << " | " << fixed (r.measured.rmsDb, 1) << " | " << fixed (r.measured.lowDb, 1)
                 << " | " << juce::String (r.cpu, 1) << " | " << r.file.getFileName()
                 << (r.entry.notes.isEmpty() ? juce::String() : " (" + r.entry.notes.joinIntoString ("; ") + ")") << " |\n";
        json.add (toJson (r));
    }

    std::vector<Comparison> comparisons;
    juce::StringArray gone;

    if (options.compareWith != juce::File())
    {
        // When the filter or --state played only some, the rest of the
        // earlier run is not "gone": only what was asked for is compared.
        comparisons = compare (results, folder, options.compareWith, gone);

        if (options.filter.isNotEmpty() || ! options.states.isEmpty())
            gone.clear();

        int same = 0;
        std::printf ("\nAgainst %s:\n", options.compareWith.getFullPathName().toRawUTF8());

        for (size_t i = 0; i < results.size(); ++i)
        {
            const auto& c = comparisons[i];
            const auto& r = results[i];

            if (c.kind == Comparison::Kind::same)
            {
                ++same;
                continue;
            }

            if (c.kind == Comparison::Kind::added)
                std::printf ("  new      %s %s\n", r.entry.instrument->label, r.entry.name.toRawUTF8());
            else
                std::printf ("  changed  %-15s %-32s diff peak %7s dBFS   peak %+5.1f  rms %+5.1f  low %+5.1f dB\n",
                             r.entry.instrument->label, r.entry.name.substring (0, 32).toRawUTF8(),
                             fixed (c.differenceDb, 1).toRawUTF8(), c.peakDb, c.rmsDb, c.lowDb);
        }

        for (const auto& g : gone)
            std::printf ("  gone     %s\n", g.toRawUTF8());

        std::printf ("  %d the same byte for byte, %d changed or new, %d gone\n",
                     same, (int) results.size() - same, gone.size());
    }

    folder.getChildFile ("presets.md").replaceWithText (markdown);
    folder.getChildFile ("presets.json").replaceWithText (juce::JSON::toString (juce::var (json)));
    folder.getChildFile ("index.html").replaceWithText (html (results, comparisons, gone, options.compareWith));

    std::printf ("\n%d problem(s). Report: %s\n", problems, folder.getChildFile ("index.html").getFullPathName().toRawUTF8());
    return problems;
}

//==============================================================================
namespace
{
    // What tracktion's 4OSC played each case at in v0.34.1: the mean power of
    // the mono sum over the audition's render (the phrase and a second of
    // tail), averaged over 32 renders, in dBFS. 4OSC started every note's
    // oscillators at random phases, so a unison stack or notes sharing a
    // partial came out a little louder or softer each render (up to 4 dB
    // apart for Reese Bass): one render is no reference. Rendered by the
    // v0.34.1 carve-render with --audition-presets and the case, as a
    // <PLUGIN type="4osc"> state (a factory preset: the bank's values, which
    // have not changed since), given as --state 32 times.
    struct LevelCase
    {
        enum Source { fresh, factory, oldSong };

        const char* name;
        Source source;
        double v034Db;
        const char* oldState = nullptr;   // oldSong: the 4OSC state, loaded as a song load does
    };

    const LevelCase levelCases[]
    {
        // What the app gives a new Slate generator (sync::newInstrumentState),
        // as 0.34 gave a new 4OSC.
        { "New Slate",      LevelCase::fresh,   -15.61 },
        // The synth's own defaults, from an old song: <PLUGIN type="4osc"/>.
        { "Default",        LevelCase::oldSong, -18.70, R"(<PLUGIN type="4osc"/>)" },
        { "Fat Saw Bass",   LevelCase::factory, -22.25 },
        { "Sub Bass",       LevelCase::factory, -20.43 },
        { "Reese Bass",     LevelCase::factory, -21.56 },
        { "Acid Squelch",   LevelCase::factory, -26.81 },
        // Not 4OSC's level (-27.71): made louder and wider on purpose when a
        // unison stack became as loud as one voice. Slate's own since then.
        { "Supersaw Lead",  LevelCase::factory, -23.29 },
        { "Square Lead",    LevelCase::factory, -19.75 },
        { "Chip Lead",      LevelCase::factory, -19.32 },
        { "Soft Pluck",     LevelCase::factory, -30.44 },
        { "Brass Stab",     LevelCase::factory, -22.41 },
        { "Warm Pad",       LevelCase::factory, -24.06 },
        { "Organ",          LevelCase::factory, -20.65 },
        { "Glass Keys",     LevelCase::factory, -25.02 },
        // A factory sound as a 0.34 song saved it, with what 4OSC had and
        // Slate does not (its effects, a modulation matrix).
        { "Acid Squelch",   LevelCase::oldSong, -26.81,
          R"(<PLUGIN type="4osc" waveShape1="3" filterType="1" filterSlope="24" filterFreq="56" filterResonance="78" )"
          R"(filterAmount="0.7" filterVelocity="40" filterAttack="0" filterDecay="0.22" filterSustain="10" filterRelease="0.1" )"
          R"(ampAttack="0.001" ampDecay="0.25" ampSustain="85" ampRelease="0.05" voiceMode="1" legato="60" masterLevel="0" )"
          R"(distortionOn="0" reverbOn="0" delayOn="0" chorusOn="0"><MODMATRIX/></PLUGIN>)" },
    };

    // The master fader's default went from -3 dB to unity after v0.34
    // (MasterBus::defaultVolumeDb): every instrument renders 3 dB louder than
    // it did then, through no change of its own.
    constexpr double masterSince034Db = 3.0;

    // Renders of one case, one after another in one song, so that each is a
    // fresh set of the synth's random phases as 4OSC's 32 renders were.
    constexpr int repeats = 32;
    constexpr double repeatEveryBeats = 12.0;

    constexpr double toleranceDb = 0.5;
} // namespace

int runSlateLevelCheck (RenderSong render)
{
    const auto& slate = instruments[0];
    jassert (juce::String (slate.pluginType) == plugins::SlatePlugin::xmlTypeName);

    const auto names = plugins::presets::getFactoryPresetNames (juce::String (slate.pluginType));
    const auto secondsPerBeat = 60.0 / phraseTempo;
    const auto folder = juce::File::createTempFile ("slate-level");
    folder.createDirectory();
    int failures = 0;

    std::printf ("%-22s %-9s %9s %9s %7s\n", "case", "loaded as", "0.34 dB", "now dB", "diff");

    for (const auto& c : levelCases)
    {
        juce::ValueTree state;

        if (c.source == LevelCase::fresh)
        {
            state = sync::newInstrumentState (slate.pluginType);
        }
        else if (c.source == LevelCase::oldSong)
        {
            if (auto xml = juce::parseXML (juce::String (c.oldState)))
                state = model::upgradeLegacyInstrumentState (juce::ValueTree::fromXml (*xml));
        }
        else if (const auto index = names.indexOf (c.name); index >= 0)
        {
            state = capturePreset (slate.pluginType, index);
        }

        if (! state.isValid())
        {
            std::printf ("%-22s no such preset\n", c.name);
            ++failures;
            continue;
        }

        auto song = model::Song::create (juce::String ("Slate level - ") + c.name);
        song.setTempo (phraseTempo, nullptr);
        auto generator = song.addGenerator (slate.label, slate.generatorType, nullptr);
        generator.setInternalState (state, nullptr);
        const auto pattern = writePhrase (generator, phraseFor (slate, c.name));

        for (int i = 0; i < repeats; ++i)
            song.getPlaylist().addClip (generator, pattern, i * repeatEveryBeats, nullptr);

        const auto file = folder.getChildFile ("level.wav");
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader;

        if (render (song, file, 44100.0))
            reader.reset (formats.createReaderFor (file));

        if (reader == nullptr)
        {
            std::printf ("%-22s render failed\n", c.name);
            ++failures;
            continue;
        }

        const auto length = (int) reader->lengthInSamples;
        const auto channels = (int) reader->numChannels;
        juce::AudioBuffer<float> buffer (channels, length);
        reader->read (&buffer, 0, length, 0, true, true);

        // Each repeat over what the audition renders: the phrase and a second.
        const auto rate = reader->sampleRate;
        const auto window = juce::roundToInt ((phraseBeats * secondsPerBeat + 1.0) * rate);
        double power = 0.0;

        for (int i = 0; i < repeats; ++i)
        {
            const auto start = juce::roundToInt (i * repeatEveryBeats * secondsPerBeat * rate);

            for (int s = start; s < start + window && s < length; ++s)
            {
                double sum = 0.0;

                for (int ch = 0; ch < channels; ++ch)
                    sum += (double) buffer.getSample (ch, s);

                const auto mono = sum / channels;
                power += mono * mono;
            }
        }

        const auto nowDb = 10.0 * std::log10 (std::max (1.0e-20, power / ((double) window * repeats)));
        const auto thenDb = c.v034Db + masterSince034Db;
        const auto diff = nowDb - thenDb;
        const bool ok = std::abs (diff) <= toleranceDb;

        if (! ok)
            ++failures;

        const char* const sources[] { "new", "factory", "old song" };
        std::printf ("%-22s %-9s %9.2f %9.2f %+7.2f %s\n", c.name, sources[c.source],
                     thenDb, nowDb, diff, ok ? "" : "  more than 0.5 dB from 0.34");
        std::fflush (stdout);
    }

    folder.deleteRecursively();
    std::printf ("\n%d case(s) more than %.1f dB from v0.34's level\n", failures, toleranceDb);
    return failures;
}

}
