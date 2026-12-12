#include "ReinitialiseCheck.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <set>
#include <iostream>

#include "plugins/BreakPlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/SoundFontPlugin.h"
#include "sync/EngineIds.h"

namespace te = tracktion;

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
    // effect), from wherever it is now. beforeBlock, if given, is called with
    // each block's index before it is played.
    std::vector<float> play (te::Plugin& plugin, bool instrument, const std::function<void (int)>& beforeBlock = {})
    {
        const auto total = (std::int64_t) (seconds * sampleRate);
        std::vector<float> out;
        out.reserve ((size_t) total * 2);

        juce::AudioBuffer<float> buffer (2, blockSize);
        te::MidiMessageArray midi;
        std::uint32_t noise = 0x9e3779b9u;

        for (std::int64_t position = 0; position < total; position += blockSize)
        {
            const auto n = (int) std::min<std::int64_t> (blockSize, total - position);
            juce::AudioBuffer<float> block (buffer.getArrayOfWritePointers(), 2, n);
            midi.clear();

            if (beforeBlock)
                beforeBlock ((int) (position / blockSize));

            if (instrument)
            {
                block.clear();
                const auto start = (double) position / sampleRate, end = (double) (position + n) / sampleRate;
                for (const auto& note : notes)
                {
                    if (note.on >= start && note.on < end)
                        midi.addMidiMessage (juce::MidiMessage::noteOn (1, note.key, (juce::uint8) 100), note.on - start, te::MPESourceID {});
                    if (note.off >= start && note.off < end)
                        midi.addMidiMessage (juce::MidiMessage::noteOff (1, note.key), note.off - start, te::MPESourceID {});
                }
                midi.sortByTimestamp();
            }
            else
            {
                fillInput (block, position, noise);
            }

            const te::TimeRange time (te::TimePosition::fromSamples (position, sampleRate),
                                      te::TimePosition::fromSamples (position + n, sampleRate));
            te::PluginRenderContext context (&block, juce::AudioChannelSet::canonicalChannelSet (2), 0, n, &midi, 0.0, time,
                                             true, false, true, false);
            plugin.applyToBufferWithAutomation (context);

            for (int s = 0; s < n; ++s)
            {
                out.push_back (block.getSample (0, s));
                out.push_back (block.getSample (1, s));
            }
        }

        return out;
    }

    // Initialised and reset as the mix analysis does it (sync/CoreRender.cpp)
    // and let go of afterwards.
    std::vector<float> render (te::Plugin& plugin, bool instrument, const std::function<void (int)>& beforeBlock = {})
    {
        plugin.baseClassInitialise ({ te::TimePosition(), sampleRate, blockSize });
        plugin.reset();
        auto out = play (plugin, instrument, beforeBlock);
        plugin.baseClassDeinitialise();
        return out;
    }

    // Played, then reset() alone while it stays initialised -- what the mix
    // analysis does when playback already holds the plugin -- and played
    // again: the second time must be a new instance's.
    std::vector<float> renderAfterReset (te::Plugin& plugin, bool instrument)
    {
        plugin.baseClassInitialise ({ te::TimePosition(), sampleRate, blockSize });
        plugin.reset();
        play (plugin, instrument);
        plugin.reset();
        auto out = play (plugin, instrument);
        plugin.baseClassDeinitialise();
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
    // plugin (moving it onto Carve's own type, say) changed its sound.
    void dumpRenders (te::Plugin& plugin, bool instrument, const juce::File& folder, const juce::String& type)
    {
        auto write = [&] (const juce::String& variant, const std::vector<float>& samples)
        {
            const auto file = folder.getChildFile (type + "-" + variant + ".f32");
            file.replaceWithData (samples.data(), samples.size() * sizeof (float));
        };

        auto parameters = plugin.getAutomatableParameters();
        auto setAll = [&] (auto valueFor)
        {
            for (int i = 0; i < parameters.size(); ++i)
                parameters[i]->setNormalisedParameter (valueFor (i), juce::sendNotificationSync);
        };

        std::vector<float> defaults;
        for (auto* parameter : parameters)
            defaults.push_back (parameter->getCurrentNormalisedValue());

        write ("default", render (plugin, instrument));

        for (auto value : { 0.0f, 0.2f, 0.55f, 0.9f, 1.0f })
        {
            setAll ([value] (int) { return value; });
            write ("at" + juce::String (value, 2), render (plugin, instrument));
        }

        write ("moving", render (plugin, instrument, [&] (int block)
        {
            setAll ([block] (int i) { return 0.5f + 0.5f * (float) std::sin (0.37 * block + i); });
        }));

        setAll ([&defaults] (int i) { return defaults[(size_t) i]; });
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
    // (EditSync); without it both are silent and the check would prove
    // nothing. The font is TinySoundFont's example (CMakeLists.txt).
    void giveSource (te::Plugin& plugin)
    {
        if (auto* player = dynamic_cast<plugins::SoundFontPlugin*> (&plugin))
        {
           #ifdef CARVE_TEST_SOUNDFONT
            player->setSource (juce::File (CARVE_TEST_SOUNDFONT), 0, 0);
           #endif
        }
        else if (auto* slicer = dynamic_cast<plugins::BreakPlugin*> (&plugin))
        {
            static const auto loop = makeTestLoop();
            std::vector<double> starts;
            for (int i = 0; i < 16; ++i)
                starts.push_back (i * 0.125);
            slicer->setSource (loop, starts, 0.0, 120.0);
        }
    }

    juce::String describe (double at)
    {
        return at < 0.0 ? juce::String ("same") : "differs from " + juce::String (at, 3) + " s";
    }
}

int runReinitialiseChecks (te::Engine& engine)
{
    auto edit = te::Edit::createSingleTrackEdit (engine, te::Edit::forRendering);
    edit->ensureNumberOfAudioTracks (2);
    auto tracks = te::getAudioTracks (*edit);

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

    // Known to differ, and left so. Modelled Drums: its cymbals' round robin
    // is seeded from the clock (DrumModelKit), and it may be retired.
    const std::set<juce::String> known { "carveDrumModel" };

    // reset() alone, while held initialised, leaves something of what they
    // played. Each leaves the list when it moves onto Carve's own plugin type
    // (kernels/plugin/PluginKernel.h), whose reset makes the kernel new.
    const std::set<juce::String> resetKnown { "carveDrumModel" };

    int failed = 0;
    for (const auto& c : cases)
    {
        // Two instances, each on a track of its own, as a song has them.
        auto first = edit->getPluginCache().createNewPlugin (c.type, {});
        auto second = edit->getPluginCache().createNewPlugin (c.type, {});
        if (first == nullptr || second == nullptr)
        {
            std::cout << "  FAIL " << c.type << ": could not be made\n";
            ++failed;
            continue;
        }
        tracks[0]->pluginList.insertPlugin (first, 0, nullptr);
        tracks[1]->pluginList.insertPlugin (second, 0, nullptr);
        giveSource (*first);
        giveSource (*second);

        const auto fresh = render (*first, c.instrument);
        const auto again = render (*first, c.instrument);
        const auto other = render (*second, c.instrument);

        const auto resetAt = firstDifference (fresh, renderAfterReset (*first, c.instrument));

        const auto againAt = firstDifference (fresh, again);
        const auto otherAt = firstDifference (fresh, other);
        const auto resetOk = resetAt < 0.0 || resetKnown.count (c.type) > 0;
        const auto ok = againAt < 0.0 && otherAt < 0.0 && resetOk;
        const auto isKnown = known.count (c.type) > 0;
        if (! ok && ! isKnown)
            ++failed;

        std::cout << "  " << (ok ? "ok  " : isKnown ? "known" : "FAIL") << " " << c.type.paddedRight (' ', 22)
                  << " peak " << juce::String (juce::Decibels::gainToDecibels (peakOf (fresh), -200.0f), 1).paddedLeft (' ', 6) << " dB"
                  << "   initialised again: " << describe (againAt)
                  << "   second instance: " << describe (otherAt)
                  << "   reset alone: " << describe (resetAt) << (resetAt >= 0.0 && resetOk ? " (known)" : "") << "\n";

        if (const auto dump = juce::SystemStats::getEnvironmentVariable ("CARVE_REINITIALISE_DUMP", {}); dump.isNotEmpty())
        {
            const juce::File folder (dump);
            folder.createDirectory();
            dumpRenders (*first, c.instrument, folder, c.type);
        }

        first->deleteFromParent();
        second->deleteFromParent();
    }

    std::cout << "\n" << failed << " of " << cases.size() << " plugin types render differently"
              << " (not counting the known: Modelled Drums, and the " << (resetKnown.size() - 1)
              << " that reset() alone does not yet bring back)\n";
    return failed;
}

} // namespace carve::test
