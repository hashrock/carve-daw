// The C++ half of compare.sh: renders every case in cases.json through
// carve-daw's real DrumSynthPlugin and GabberKickPlugin -- created by type
// name in a tracktion Edit, settings written to the plugin's tree the way a
// preset or a saved song writes them, then driven with applyToBuffer in
// 512-sample blocks with MIDI timestamped in seconds within the block, as
// tracktion delivers it. Writes channel 0 as raw f32, one file per case, and
// prints one line per case: name, prepare seconds, render seconds.
//
//   ref_render <cases.json> <outdir> <scratch dir for tracktion's settings>
//
// Nothing in carve-daw's sources is changed: build.sh compiles its plugin
// .cpp files as they are and links them against carve-daw's engine library.

#include <tracktion_engine/tracktion_engine.h>

#include "plugins/DrumSynthPlugin.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/presets/FactoryBanks.h"

#include <chrono>
#include <cstdio>
#include <fstream>

namespace te = tracktion;
using namespace carve::plugins;

namespace
{
constexpr int blockSize = 512;

// Keep tracktion's settings files out of the user's Library.
struct ScratchStorage : te::PropertyStorage
{
    explicit ScratchStorage (juce::File d) : te::PropertyStorage ("carve-core-reference"), dir (d) {}
    juce::File getAppCacheFolder() override  { return dir; }
    juce::File getAppPrefsFolder() override  { return dir; }
    juce::File dir;
};

struct NoDevices : te::EngineBehaviour
{
    bool autoInitialiseDeviceManager() override  { return false; }
};

// jassert is compiled out in this (release) build; these checks must not be.
#define CHECK(cond) do { if (! (cond)) { std::fprintf (stderr, "check failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); std::abort(); } } while (false)

double seconds (std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - since).count();
}

// Drum Synth: a preset is its bank entry's properties; the knobs the case
// names go on top. Then every parameter re-reads its CachedValue, which is
// where the value is clipped to the parameter's range -- exactly what
// presets::replaceSettings does.
void applyDrumSynthSettings (DrumSynthPlugin& p, const juce::var& spec)
{
    if (spec.hasProperty ("preset"))
    {
        const auto bank = presets::banks::drumSynth();
        const auto& ref = spec["preset"];
        const presets::banks::Preset* preset = nullptr;

        for (size_t i = 0; i < bank.presets.size(); ++i)
            if ((ref.isString() && ref.toString() == bank.presets[i].name) || (! ref.isString() && (int) ref == (int) i))
                preset = &bank.presets[i];

        CHECK (preset != nullptr);

        for (const auto& s : preset->settings)
            p.state.setProperty (s.id, s.value, nullptr);
    }

    for (const auto& prop : spec.getDynamicObject()->getProperties())
        if (prop.name != juce::Identifier ("type") && prop.name != juce::Identifier ("preset"))
            p.state.setProperty (prop.name, (double) prop.value, nullptr);

    for (auto* parameter : p.getAutomatableParameters())
        parameter->updateFromAttachedValue();
}

// Gabber Kick: the patch built the way the editor builds one, then setPatch,
// which writes it to the tree -- stages as JSON text -- and reads it back.
void applyGabberSettings (GabberKickPlugin& p, const juce::var& spec)
{
    int index = 0;

    if (spec.hasProperty ("preset"))
    {
        const auto& ref = spec["preset"];

        for (int i = 0; i < gabber::numFactoryPresets; ++i)
            if ((ref.isString() && ref.toString() == gabber::getFactoryPresetName (i)) || (! ref.isString() && (int) ref == i))
                index = i;
    }

    auto patch = gabber::getFactoryPreset (index);

    auto number = [&spec] (const char* name, double& field)
    {
        if (spec.hasProperty (name))
            field = (double) spec[name];
    };

    number ("base", patch.base);
    number ("sweep", patch.sweep);
    number ("pitchDecay", patch.pitchDecay);
    number ("attack", patch.attack);
    number ("duration", patch.duration);
    number ("click", patch.click);
    number ("noise", patch.noise);
    number ("gain", patch.gain);

    if (spec.hasProperty ("normalize"))
        patch.normalize = (bool) spec["normalize"];

    if (spec.hasProperty ("stages"))
        patch.stages = gabber::stagesFromJson (juce::JSON::toString (spec["stages"]));

    p.setPatch (patch);
}

bool renderCase (te::Edit& edit, const juce::var& c, const juce::File& outDir)
{
    const auto name = c["name"].toString();
    const double rate = c["rate"];
    const int total = c["samples"];
    const int repeat = c.hasProperty ("repeat") ? (int) c["repeat"] : 1;
    const auto& spec = c["instrument"];
    const auto type = spec["type"].toString();
    const auto* events = c["events"].getArray();

    std::vector<float> out ((size_t) total);
    double prepareSeconds = 0.0, renderSeconds = 0.0;

    for (int r = 0; r < repeat; ++r)
    {
        const auto t0 = std::chrono::steady_clock::now();

        te::Plugin::Ptr plugin;

        if (type == "drumSynth")
        {
            plugin = edit.getPluginCache().createNewPlugin (DrumSynthPlugin::xmlTypeName, {});
            applyDrumSynthSettings (*dynamic_cast<DrumSynthPlugin*> (plugin.get()), spec);
        }
        else
        {
            plugin = edit.getPluginCache().createNewPlugin (GabberKickPlugin::xmlTypeName, {});

            if (! (bool) c.getProperty ("cppFresh", false))
                applyGabberSettings (*dynamic_cast<GabberKickPlugin*> (plugin.get()), spec);
        }

        plugin->baseClassInitialise ({ te::TimePosition(), rate, blockSize });

        if (auto* kick = dynamic_cast<GabberKickPlugin*> (plugin.get()))
        {
            // initialise() renders synchronously; the plugin's own thread may
            // also be working, so wait until what can be heard is the patch.
            while (kick->isRenderPending() || kick->getRenderedKick()->sampleRate != rate)
                juce::Thread::sleep (1);
        }

        prepareSeconds += seconds (t0);

        const auto t1 = std::chrono::steady_clock::now();
        juce::AudioBuffer<float> buffer (2, blockSize);
        te::MidiMessageArray midi;
        size_t next = 0;

        for (int start = 0; start < total; start += blockSize)
        {
            const int n = std::min (blockSize, total - start);
            midi.clear();

            while (next < (size_t) events->size() && (int) (*events)[(int) next][0] < start + n)
            {
                const auto& e = (*events)[(int) next];
                const int offset = (int) e[0] - start;
                const auto timestamp = offset / rate;
                // The plugin rounds the timestamp back to a sample; it must land where the Rust side puts it.
                CHECK (juce::roundToInt (timestamp * rate) == offset);
                midi.addMidiMessage (juce::MidiMessage::noteOn (1, (int) e[1], (juce::uint8) (int) e[2]), timestamp, {});
                ++next;
            }

            te::PluginRenderContext rc (&buffer, juce::AudioChannelSet::stereo(), 0, n, &midi, 0.0,
                                        te::TimeRange (te::TimePosition::fromSamples (start, rate),
                                                       te::TimePosition::fromSamples (start + n, rate)),
                                        true, false, true, false);
            plugin->applyToBuffer (rc);

            for (int i = 0; i < n; ++i)
            {
                CHECK (juce::exactlyEqual (buffer.getSample (0, i), buffer.getSample (1, i)));
                out[(size_t) (start + i)] = buffer.getSample (0, i);
            }
        }

        renderSeconds += seconds (t1);
        plugin->baseClassDeinitialise();
    }

    outDir.getChildFile (name + ".f32").replaceWithData (out.data(), out.size() * sizeof (float));
    std::printf ("%s\t%.6f\t%.6f\n", name.toRawUTF8(), prepareSeconds / repeat, renderSeconds / repeat);
    std::fflush (stdout);
    return true;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc != 4)
    {
        std::fprintf (stderr, "usage: ref_render <cases.json> <outdir> <scratch>\n");
        return 2;
    }

    juce::ScopedJuceInitialiser_GUI init;

    const juce::File scratch (juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));
    scratch.createDirectory();

    te::Engine engine (std::make_unique<ScratchStorage> (scratch), nullptr, std::make_unique<NoDevices>());
    engine.getPluginManager().createBuiltInType<DrumSynthPlugin>();
    engine.getPluginManager().createBuiltInType<GabberKickPlugin>();

    auto edit = te::Edit::createSingleTrackEdit (engine);

    const auto cases = juce::JSON::parse (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    const juce::File outDir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    outDir.createDirectory();

    for (const auto& c : *cases.getArray())
        renderCase (*edit, c, outDir);

    return 0;
}
