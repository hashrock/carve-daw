#include "ReinitialiseCheck.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <set>
#include <iostream>

#include <juce_audio_formats/juce_audio_formats.h>

#include "plugins/BreakPlugin.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/LiveShared.h"
#include "plugins/SoundFontPlugin.h"
#include "sync/InstrumentTypes.h"
#include "sync/ModelInstances.h"

namespace carve::test
{

namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;
    constexpr double seconds = 3.5;

    struct Note
    {
        double on, off;
        int key;
    };

    // A chord held over the first second, then every key from 35 to 84 in
    // turn (a drum kit's every pad among them), the last ringing into the
    // silence: the second render starts from whatever the first one left.
    std::vector<Note> makeNotes()
    {
        std::vector<Note> n;
        for (auto key : { 36, 40, 43, 48, 60, 64 })
            n.push_back ({ 0.0, 1.0, key });
        for (int key = 35; key <= 84; ++key)
        {
            const auto on = 1.0 + 0.03 * (key - 35);
            n.push_back ({ on, on + 0.025, key });
        }
        return n;
    }
    const std::vector<Note> notes = makeNotes();

    // What an effect is fed: a tone and noise for 1.5 s, then silence for
    // its tail to ring into. The noise is the same every render.
    void fillInput (juce::AudioBuffer<float>& buffer, std::int64_t position, std::uint32_t& noise)
    {
        for (int s = 0; s < buffer.getNumSamples(); ++s)
        {
            const auto t = (double) (position + s) / sampleRate;
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            {
                noise ^= noise << 13;
                noise ^= noise >> 17;
                noise ^= noise << 5;
                const auto white = (float) noise / 4294967296.0f * 2.0f - 1.0f;
                buffer.setSample (ch, s, t < 1.5 ? 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * t) + 0.2f * white
                                                 : 0.0f);
            }
        }
    }

    // The plugin's output for the notes (an instrument) or the input (an
    // effect), prepared anew (what carve-core does for each render) and
    // played from the start. `values` holds each parameter's value; set, if
    // given, is called with each block's index before it is played, and may
    // change them.
    std::vector<float> render (plugins::CorePlugin& plugin, bool instrument,
                               const std::function<void (int, std::vector<float>&)>& beforeBlock = {})
    {
        plugin.prepare (sampleRate, blockSize);

        std::vector<float> values (plugin.getNumParameters());
        plugin.getValues (values);

        const auto total = (std::int64_t) (seconds * sampleRate);
        std::vector<float> out;
        out.reserve ((size_t) total * 2);

        // A sidechained effect has its trigger channels too, left silent.
        const auto numChannels = std::max (2, plugin.getNumInputChannels());
        juce::AudioBuffer<float> buffer (numChannels, blockSize);
        std::vector<juce::MidiMessage> messages;
        std::vector<const juce::MidiMessage*> pointers;
        std::uint32_t noise = 0x9e3779b9u;

        for (std::int64_t position = 0; position < total; position += blockSize)
        {
            const auto n = (int) std::min<std::int64_t> (blockSize, total - position);
            buffer.clear();
            juce::AudioBuffer<float> stereo (buffer.getArrayOfWritePointers(), 2, n);
            messages.clear();
            pointers.clear();

            if (beforeBlock)
                beforeBlock ((int) (position / blockSize), values);

            if (instrument)
            {
                const auto start = (double) position / sampleRate, end = (double) (position + n) / sampleRate;
                for (const auto& note : notes)
                {
                    if (note.on >= start && note.on < end)
                        messages.push_back (juce::MidiMessage::noteOn (1, note.key, (juce::uint8) 100).withTimeStamp (note.on - start));
                    if (note.off >= start && note.off < end)
                        messages.push_back (juce::MidiMessage::noteOff (1, note.key).withTimeStamp (note.off - start));
                }
                std::stable_sort (messages.begin(), messages.end(),
                                  [] (const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
                for (const auto& message : messages)
                    pointers.push_back (&message);
            }
            else
            {
                fillInput (stereo, position, noise);
            }

            kernels::ProcessBlock block;
            block.channels = buffer.getArrayOfWritePointers();
            block.numChannels = numChannels;
            block.numSamples = n;
            block.parameters = values;
            block.time = (double) position / sampleRate;
            block.playing = true;
            block.rendering = true;
            if (plugin.getInfo().takesMidi)
                block.midi = { pointers.data(), pointers.size() };
            plugin.process (block);

            for (int s = 0; s < n; ++s)
            {
                out.push_back (buffer.getSample (0, s));
                out.push_back (buffer.getSample (1, s));
            }
        }

        return out;
    }

    float peakOf (const std::vector<float>& samples)
    {
        float peak = 0.0f;
        for (auto s : samples)
            peak = std::max (peak, std::abs (s));
        return peak;
    }

    // Where two renders first part, in seconds; negative if they never do.
    double firstDifference (const std::vector<float>& a, const std::vector<float>& b)
    {
        // Bit for bit: a NaN in both is the same render.
        for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
            if (std::bit_cast<std::uint32_t> (a[i]) != std::bit_cast<std::uint32_t> (b[i]))
                return (double) (i / 2) / sampleRate;
        return a.size() == b.size() ? -1.0 : 0.0;
    }

    // CARVE_REINITIALISE_DUMP=<folder>: each type's renders as raw 32-bit
    // floats (interleaved stereo), at its defaults, with every parameter at
    // one normalised value, and with every parameter moving block by block.
    // Two builds' folders compared with cmp tell whether a change to a
    // plugin changed its sound.
    void dumpRenders (plugins::CorePlugin& plugin, bool instrument, const juce::File& folder, const juce::String& type)
    {
        auto write = [&] (const juce::String& variant, const std::vector<float>& samples)
        {
            const auto file = folder.getChildFile (type + "-" + variant + ".f32");
            file.replaceWithData (samples.data(), samples.size() * sizeof (float));
        };

        auto setAll = [&plugin] (std::vector<float>& values, auto normalisedFor)
        {
            for (size_t i = 0; i < values.size(); ++i)
            {
                const auto& p = plugin.getParameterInfo (i);
                values[i] = juce::NormalisableRange<float> (p.start, p.end, p.interval, p.skew).convertFrom0to1 (normalisedFor ((int) i));
            }
        };

        write ("default", render (plugin, instrument));

        for (auto value : { 0.0f, 0.2f, 0.55f, 0.9f, 1.0f })
            write ("at" + juce::String (value, 2), render (plugin, instrument, [&] (int, std::vector<float>& values)
            {
                setAll (values, [value] (int) { return value; });
            }));

        write ("moving", render (plugin, instrument, [&] (int block, std::vector<float>& values)
        {
            setAll (values, [block] (int i) { return 0.5f + 0.5f * (float) std::sin (0.37 * block + i); });
        }));
    }

    // A loop for the break slicer to cut: a decaying tone and noise burst
    // every eighth of a second, different in pitch each time so slices tell
    // apart. Written once, to the temporary folder.
    juce::File makeTestLoop()
    {
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-reinitialise-loop.wav");
        constexpr double rate = 44100.0;
        constexpr int frames = 88200;
        juce::AudioBuffer<float> loop (2, frames);
        std::uint32_t noise = 0x12345678u;
        for (int i = 0; i < frames; ++i)
        {
            const int hit = i / 5512;
            const double t = (i % 5512) / rate;
            noise ^= noise << 13;
            noise ^= noise >> 17;
            noise ^= noise << 5;
            const auto white = (float) noise / 4294967296.0f * 2.0f - 1.0f;
            const auto tone = (float) std::sin (2.0 * juce::MathConstants<double>::pi * (110.0 * (1 + hit % 5)) * t);
            const auto envelope = (float) std::exp (-t * 30.0);
            loop.setSample (0, i, 0.5f * envelope * (tone + 0.3f * white));
            loop.setSample (1, i, 0.5f * envelope * (tone - 0.3f * white));
        }
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        const auto options = juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24);
        if (auto writer = juce::WavAudioFormat().createWriterFor (stream, options))
            writer->writeFromAudioSampleBuffer (loop, 0, frames);
        return file;
    }

    // What a SoundFont player or a break slicer plays is set from outside
    // (LiveSync); without it both are silent and the check would prove
    // nothing. The font is TinySoundFont's example (CMakeLists.txt). The
    // slicer plays from the Shared kept for its model id, as in the app.
    void giveSource (plugins::CorePlugin& plugin)
    {
       #ifdef CARVE_TEST_SOUNDFONT
        plugins::setSoundFontSource (plugin, juce::File (CARVE_TEST_SOUNDFONT), 0, 0);
       #else
        juce::ignoreUnused (plugin);
       #endif
    }

    // Kept for `key` until the result goes.
    auto giveBreakSource (const juce::String& key)
    {
        static const auto loop = makeTestLoop();
        std::vector<double> starts;
        for (int i = 0; i < 16; ++i)
            starts.push_back (i * 0.125);
        auto shared = plugins::LiveShared::obtain<kernels::breakslicer::BreakSlicer> (key);
        plugins::setBreakSource (*shared, loop, starts, 0.0, 120.0);
        return shared;
    }

    juce::String describe (double at)
    {
        return at < 0.0 ? juce::String ("same") : "differs from " + juce::String (at, 3) + " s";
    }
}

int runReinitialiseChecks()
{
    struct Case
    {
        juce::String type;
        bool instrument;
    };
    std::vector<Case> cases;
    std::set<juce::String> seen;   // a plugin plays more than one generator type
    for (const auto& row : sync::getInstrumentPlugins())
        if (seen.insert (row.pluginType).second)
            cases.push_back ({ row.pluginType, true });
    for (const auto& row : plugins::getEffectDescriptors())
        if (const auto type = plugins::getEngineEffectType (row.type); seen.insert (type).second)
            cases.push_back ({ type, false });

    int failed = 0, skipped = 0;
    for (const auto& c : cases)
    {
        // An external plugin is the plugin's own business.
        if (! plugins::isCorePluginType (c.type))
        {
            std::cout << "  --   " << c.type.paddedRight (' ', 22) << " not one of Carve's\n";
            ++skipped;
            continue;
        }

        // Two instances of a new one's tree, each with a model id of its own,
        // as carve-core makes them for an export or the mix analysis.
        const auto state = c.instrument ? sync::newInstrumentState (c.type) : plugins::newEffectState (c.type);
        const juce::String firstKey ("reinitialise:first"), secondKey ("reinitialise:second");
        const auto firstLoop = giveBreakSource (firstKey);
        const auto secondLoop = giveBreakSource (secondKey);
        auto first = plugins::makeCorePlugin (state, firstKey, true);
        auto second = plugins::makeCorePlugin (state.createCopy(), secondKey, true);
        // The singers and the ducker play only from what the sync hands the
        // Shared kept for their model id (their prepared notes, the kick's
        // triggers): nothing of their own to leave behind between renders.
        if (first == nullptr || second == nullptr)
        {
            std::cout << "  --   " << c.type.paddedRight (' ', 22) << " plays only from the sync's Shared\n";
            ++skipped;
            continue;
        }
        giveSource (*first);
        giveSource (*second);

        const auto fresh = render (*first, c.instrument);
        const auto again = render (*first, c.instrument);
        const auto other = render (*second, c.instrument);

        const auto againAt = firstDifference (fresh, again);
        const auto otherAt = firstDifference (fresh, other);
        const auto ok = againAt < 0.0 && otherAt < 0.0;
        if (! ok)
            ++failed;

        std::cout << "  " << (ok ? "ok  " : "FAIL") << " " << c.type.paddedRight (' ', 22)
                  << " peak " << juce::String (juce::Decibels::gainToDecibels (peakOf (fresh), -200.0f), 1).paddedLeft (' ', 6) << " dB"
                  << "   prepared again: " << describe (againAt)
                  << "   second instance: " << describe (otherAt) << "\n";

        if (const auto dump = juce::SystemStats::getEnvironmentVariable ("CARVE_REINITIALISE_DUMP", {}); dump.isNotEmpty())
        {
            const juce::File folder (dump);
            folder.createDirectory();
            dumpRenders (*first, c.instrument, folder, c.type);
        }

        plugins::LiveShared::forget ({ firstKey, secondKey });
    }

    std::cout << "\n" << failed << " of " << cases.size() - (size_t) skipped << " plugin types render differently ("
              << skipped << " not checked)\n";
    return failed;
}

} // namespace carve::test
