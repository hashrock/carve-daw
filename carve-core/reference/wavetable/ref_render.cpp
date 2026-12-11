// The C++ half of compare.sh: renders a case with carve-daw's own Wavetable
// kernel (WavetableDsp.cpp / WavetableEngine.cpp, compiled unmodified) the way
// the Rust side does -- 512-sample blocks, each event in a MidiBuffer at its
// offset, Engine::render (left, right, n, midi).
//
//   ref_render <name.case> <out.f32>     writes left then right, raw f32;
//                                        prints the render seconds (per repeat)
//   ref_render --table <index> <out.f32> writes a factory table, for diffing
//   ref_render --defaults <name.case>    checks the case's settings against
//                                        makeSettings() of the plugin's
//                                        defaults (WavetableParams.cpp)
//
// A .case file is written by examples/wavetable_reference.rs: the settings
// with floats as their bits, and the events.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "kernels/wavetable/WavetableEngine.h"
#include "kernels/wavetable/WavetableParams.h"

using namespace carve::kernels::wt;

namespace
{
    struct Ev { int at; juce::MidiMessage message; };

    struct Case
    {
        int samples = 0, repeat = 1;
        std::map<std::string, float> f;
        std::map<std::string, int> i;
        std::vector<Ev> events;
    };

    Case read (const char* path)
    {
        Case c;
        std::ifstream in (path);

        if (! in)
        {
            std::cerr << "cannot read " << path << "\n";
            std::exit (1);
        }

        std::string line;

        while (std::getline (in, line))
        {
            std::istringstream s (line);
            std::string kind;
            s >> kind;

            if (kind == "samples")  s >> c.samples;
            else if (kind == "repeat") s >> c.repeat;
            else if (kind == "f")
            {
                std::string key, hex;
                s >> key >> hex;
                const auto bits = (std::uint32_t) std::stoul (hex, nullptr, 16);
                float v;
                std::memcpy (&v, &bits, 4);
                c.f[key] = v;
            }
            else if (kind == "i")
            {
                std::string key;
                int v;
                s >> key >> v;
                c.i[key] = v;
            }
            else if (kind == "ev")
            {
                int at;
                std::string what;
                s >> at >> what;

                if (what == "on")       { int n, v; s >> n >> v; c.events.push_back ({ at, juce::MidiMessage::noteOn (1, n, (juce::uint8) v) }); }
                else if (what == "off") { int n; s >> n; c.events.push_back ({ at, juce::MidiMessage::noteOff (1, n) }); }
                else if (what == "bend"){ int v; s >> v; c.events.push_back ({ at, juce::MidiMessage::pitchWheel (1, v) }); }
                else if (what == "cc")  { int n, v; s >> n >> v; c.events.push_back ({ at, juce::MidiMessage::controllerEvent (1, n, v) }); }
                else { std::cerr << "unknown event " << what << "\n"; std::exit (1); }
            }
        }

        return c;
    }

    float F (const Case& c, const std::string& k)
    {
        auto it = c.f.find (k);
        if (it == c.f.end()) { std::cerr << "missing " << k << "\n"; std::exit (1); }
        return it->second;
    }

    int I (const Case& c, const std::string& k)
    {
        auto it = c.i.find (k);
        if (it == c.i.end()) { std::cerr << "missing " << k << "\n"; std::exit (1); }
        return it->second;
    }

    Settings settingsOf (const Case& c)
    {
        Settings s;

        for (int o = 0; o < 2; ++o)
        {
            auto& os = s.osc[(size_t) o];
            const auto p = "osc" + std::to_string (o) + ".";
            os.on = I (c, p + "on") != 0;
            os.position = F (c, p + "position");
            os.semitones = F (c, p + "semitones");
            os.cents = F (c, p + "cents");
            os.level = F (c, p + "level");
            os.pan = F (c, p + "pan");
            os.voices = I (c, p + "voices");
            os.detune = F (c, p + "detune");
            os.blend = F (c, p + "blend");
            os.width = F (c, p + "width");
            os.phase = F (c, p + "phase");
            os.randomPhase = F (c, p + "randomPhase");
            os.warp = (Warp) I (c, p + "warp");
            os.warpAmount = F (c, p + "warpAmount");
        }

        s.subOn = I (c, "subOn") != 0;
        s.subShape = I (c, "subShape");
        s.subOctave = I (c, "subOctave");
        s.subLevel = F (c, "subLevel");
        s.noiseOn = I (c, "noiseOn") != 0;
        s.noiseLevel = F (c, "noiseLevel");
        s.noiseColour = F (c, "noiseColour");
        s.filter = (FilterType) I (c, "filter");
        s.cutoff = F (c, "cutoff");
        s.resonance = F (c, "resonance");
        s.drive = F (c, "drive");
        s.keyTrack = F (c, "keyTrack");
        s.envAmount = F (c, "envAmount");

        auto env = [&c] (const std::string& n) -> EnvSettings
        {
            return { F (c, n + ".attack"), F (c, n + ".decay"), F (c, n + ".sustain"), F (c, n + ".release") };
        };

        s.amp = env ("amp");
        s.env2 = env ("env2");
        s.env3 = env ("env3");

        for (int i = 0; i < 2; ++i)
        {
            const auto p = "lfo" + std::to_string (i) + ".";
            s.lfo[(size_t) i] = { (LfoShape) I (c, p + "shape"), F (c, p + "rateHz"), I (c, p + "retrigger") != 0 };
        }

        for (int i = 0; i < numModSlots; ++i)
        {
            const auto p = "mod" + std::to_string (i) + ".";
            s.mod[(size_t) i] = { I (c, p + "source"), I (c, p + "dest"), F (c, p + "amount") };
        }

        s.polyphony = I (c, "polyphony");
        s.legato = I (c, "legato") != 0;
        s.glide = F (c, "glide");
        s.bendRange = F (c, "bendRange");
        s.velocity = F (c, "velocity");
        s.volume = F (c, "volume");
        return s;
    }

    // Field by field, bitwise: a fresh plugin's settings against the case's.
    int checkDefaults (const Case& c)
    {
        const auto mine = settingsOf (c);
        const auto theirs = makeSettings (getDefaultParamValues(), Choices{}, 120.0);
        int bad = 0;

        auto same = [&bad] (const char* what, auto a, auto b)
        {
            if (std::memcmp (&a, &b, sizeof (a)) != 0)
            {
                std::cout << "  differs: " << what << " " << (double) a << " vs " << (double) b << "\n";
                ++bad;
            }
        };

        for (size_t o = 0; o < 2; ++o)
        {
            const auto& a = mine.osc[o];
            const auto& b = theirs.osc[o];
            same ("on", a.on, b.on); same ("position", a.position, b.position); same ("semitones", a.semitones, b.semitones);
            same ("cents", a.cents, b.cents); same ("level", a.level, b.level); same ("pan", a.pan, b.pan);
            same ("voices", a.voices, b.voices); same ("detune", a.detune, b.detune); same ("blend", a.blend, b.blend);
            same ("width", a.width, b.width); same ("phase", a.phase, b.phase); same ("randomPhase", a.randomPhase, b.randomPhase);
            same ("warp", (int) a.warp, (int) b.warp); same ("warpAmount", a.warpAmount, b.warpAmount);
        }

        same ("subOn", mine.subOn, theirs.subOn); same ("subShape", mine.subShape, theirs.subShape);
        same ("subOctave", mine.subOctave, theirs.subOctave); same ("subLevel", mine.subLevel, theirs.subLevel);
        same ("noiseOn", mine.noiseOn, theirs.noiseOn); same ("noiseLevel", mine.noiseLevel, theirs.noiseLevel);
        same ("noiseColour", mine.noiseColour, theirs.noiseColour); same ("filter", (int) mine.filter, (int) theirs.filter);
        same ("cutoff", mine.cutoff, theirs.cutoff); same ("resonance", mine.resonance, theirs.resonance);
        same ("drive", mine.drive, theirs.drive); same ("keyTrack", mine.keyTrack, theirs.keyTrack);
        same ("envAmount", mine.envAmount, theirs.envAmount);

        for (auto [a, b] : { std::pair (mine.amp, theirs.amp), std::pair (mine.env2, theirs.env2), std::pair (mine.env3, theirs.env3) })
        {
            same ("attack", a.attack, b.attack); same ("decay", a.decay, b.decay);
            same ("sustain", a.sustain, b.sustain); same ("release", a.release, b.release);
        }

        for (size_t i = 0; i < 2; ++i)
        {
            same ("lfo shape", (int) mine.lfo[i].shape, (int) theirs.lfo[i].shape);
            same ("lfo rate", mine.lfo[i].rateHz, theirs.lfo[i].rateHz);
            same ("lfo retrigger", mine.lfo[i].retrigger, theirs.lfo[i].retrigger);
        }

        for (size_t i = 0; i < (size_t) numModSlots; ++i)
        {
            same ("mod source", mine.mod[i].source, theirs.mod[i].source);
            same ("mod dest", mine.mod[i].dest, theirs.mod[i].dest);
            same ("mod amount", mine.mod[i].amount, theirs.mod[i].amount);
        }

        same ("polyphony", mine.polyphony, theirs.polyphony); same ("legato", mine.legato, theirs.legato);
        same ("glide", mine.glide, theirs.glide); same ("bendRange", mine.bendRange, theirs.bendRange);
        same ("velocity", mine.velocity, theirs.velocity); same ("volume", mine.volume, theirs.volume);
        same ("tableA", I (c, "tableA"), defaultTableA); same ("tableB", I (c, "tableB"), defaultTableB);

        std::cout << (bad == 0 ? "defaults match makeSettings()\n" : "defaults DIFFER from makeSettings()\n");
        return bad == 0 ? 0 : 1;
    }
} // namespace

int main (int argc, char** argv)
{
    if (argc == 3 && std::string (argv[1]) == "--defaults")
        return checkDefaults (read (argv[2]));

    if (argc == 4 && std::string (argv[1]) == "--table")
    {
        // A factory table's frames, then every band-limited copy (with its
        // wrap samples), raw f32: what the Rust side's `table` writes.
        const auto t = getFactoryTable (std::stoi (argv[2]));
        std::FILE* out = std::fopen (argv[3], "wb");
        std::fwrite (t->raw.data(), sizeof (float), t->raw.size(), out);

        for (int f = 0; f < t->numFrames; ++f)
            for (int l = 0; l < numLevels; ++l)
                std::fwrite (t->get (f, l) - 1, sizeof (float), Table::stride, out);

        std::fclose (out);
        return 0;
    }

    if (argc != 3)
    {
        std::cerr << "usage: ref_render <case> <out.f32> | --defaults <case>\n";
        return 2;
    }

    const auto c = read (argv[1]);
    const auto settings = settingsOf (c);
    const auto tableA = getFactoryTable (I (c, "tableA"));
    const auto tableB = getFactoryTable (I (c, "tableB"));
    constexpr int block = 512;

    std::vector<float> left ((size_t) c.samples), right ((size_t) c.samples);
    double seconds = 0.0;

    for (int r = 0; r < c.repeat; ++r)
    {
        // Made and prepared outside the timing, as on the Rust side.
        auto engine = std::make_unique<Engine>();
        engine->prepare (44100.0);
        engine->setTables (tableA.get(), tableB.get());
        engine->setSettings (settings);

        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        size_t next = 0;

        const auto t0 = std::chrono::steady_clock::now();

        for (int start = 0; start < c.samples; start += block)
        {
            const int n = std::min (block, c.samples - start);
            midi.clear();

            while (next < c.events.size() && c.events[next].at < start + n)
            {
                midi.addEvent (c.events[next].message, c.events[next].at - start);
                ++next;
            }

            engine->render (left.data() + start, right.data() + start, n, midi);
        }

        seconds += std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    }

    std::FILE* out = std::fopen (argv[2], "wb");
    std::fwrite (left.data(), sizeof (float), left.size(), out);
    std::fwrite (right.data(), sizeof (float), right.size(), out);
    std::fclose (out);

    std::printf ("%.6f\n", seconds / c.repeat);
    return 0;
}
