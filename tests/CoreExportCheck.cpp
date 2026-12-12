#include "CoreExportCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>

#include "model/SampleSongs.h"
#include "model/SongModel.h"

#ifdef CARVE_RUST_WAVETABLE
 #include "app/RenderJob.h"
 #include "sync/EditSync.h"
 #include "sync/EngineIds.h"
 #include "sync/RenderPreroll.h"
#endif

namespace te = tracktion;

namespace carve::test
{

#ifdef CARVE_RUST_WAVETABLE
namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    void pump (int ms)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
    }

    double toDb (float x)
    {
        return x > 0.0f ? 20.0 * std::log10 ((double) x) : -999.0;
    }

    struct Rendered
    {
        juce::AudioBuffer<float> audio;
        bool byCore = false;
        juce::String error;
        double seconds = 0.0;
    };

    // One file as ExportComponent renders it, by tracktion or carve-core, from
    // an Edit of its own: tracktion's renderer does not start a plugin over
    // (an instrument's random phases go on from the last render), so two
    // renders from one Edit differ by that much even through tracktion.
    // `tracks` picks from te::getAllTracks of that Edit.
    Rendered render (te::Engine& engine, const model::Song& original, te::TimeRange range,
                     const std::function<juce::BigInteger (te::Edit&)>& tracksOf, bool masterPlugins, bool withCore)
    {
        Rendered out;
        model::Song song (original.state.createCopy());
        auto owned = te::Edit::createSingleTrackEdit (engine);
        auto& edit = *owned;
        sync::EditSync editSync (song, edit);
        pump (20);
        sync::flushSamplerLoads (edit);
        edit.getTransport().freePlaybackContext();
        const auto tracks = tracksOf (edit);
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-export-check.wav").getNonexistentSibling();

        te::Edit::ScopedRenderStatus status (edit, false);
        te::Renderer::Parameters params (edit);
        params.destFile = file;
        params.audioFormat = engine.getAudioFileFormatManager().getDefaultFormat();
        params.bitDepth = 32;
        params.sampleRateForAudio = sampleRate;
        params.blockSizeForAudio = blockSize;
        params.time = range;
        params.usePlugins = true;
        params.useMasterPlugins = masterPlugins;
        params.checkNodesForAudio = false;
        params.tracksToDo = tracks;
        const auto preroll = sync::applyPreroll (params);

        const auto started = juce::Time::getMillisecondCounterHiRes();
        auto job = app::RenderJob::create (params, song, withCore, "Check", out.error);
        if (job == nullptr)
            return out;
        out.byCore = job->isCarveCore();

        sync::RenderOutput output;
        output.bitDepth = 32;
        auto thread = job->makeThread ([preroll, output] (std::function<bool()> shouldStop)
        {
            return sync::finishPreroll (preroll, output, std::move (shouldStop));
        });
        thread->startThread();
        while (! thread->hasFinished())
            pump (5);
        out.error = job->getError();
        if (out.error.isEmpty())
            out.error = thread->getAfterRenderError();
        thread.reset();
        job.reset();
        out.seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;

        juce::WavAudioFormat wav;
        if (std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (file.createInputStream().release(), true));
            reader != nullptr)
        {
            out.audio.setSize (2, (int) reader->lengthInSamples);
            reader->read (&out.audio, 0, (int) reader->lengthInSamples, 0, true, true);
        }
        else if (out.error.isEmpty())
        {
            out.error = "no file";
        }
        file.deleteFile();
        return out;
    }

    // A plugin with latency only on a muted track. tracktion's graph still
    // lines the rest of its group up with it, so the group's Ducker reads
    // its triggers that much later; carve-core must count it too. (The
    // output as a whole is late by the same for every track, which an
    // export takes off: only what reads the song's time shows it.)
    model::Song mutedLatencySong()
    {
        using namespace model;
        auto song = Song::create ("Muted latency");
        song.setTempo (120.0, nullptr);

        auto kick = song.addGenerator ("Kick", Generator::gabberKickType, nullptr);
        auto kickPattern = kick.createPattern (nullptr, 8.0);
        for (int beat = 0; beat < 8; ++beat)
            kickPattern.addNote ((double) beat, 0.25, 36, 127, nullptr);
        song.getPlaylist().addClip (kick, kickPattern, 0.0, nullptr);

        auto group = song.addGroup ("Group", nullptr);
        auto tone = song.addGenerator ("Tone", Generator::gabberKickType, nullptr);
        auto tonePattern = tone.createPattern (nullptr, 8.0);
        for (int step = 0; step < 16; ++step)
            tonePattern.addNote (step * 0.5 + 0.25, 0.25, 48, 100, nullptr);
        song.getPlaylist().addClip (tone, tonePattern, 0.0, nullptr);
        tone.setGroupId (group.getId(), nullptr);

        auto muted = song.addGenerator ("Muted", Generator::gabberKickType, nullptr);
        muted.getEffectChain().addEffect ("carveLimiter", nullptr, nullptr);
        muted.setGroupId (group.getId(), nullptr);
        muted.setMuted (true, nullptr);

        auto ducker = group.getEffectChain().addEffect (Effect::duckerType, nullptr, nullptr);
        song.setDuckerTrigger (ducker, kick.getId(), nullptr);
        return song;
    }

   #ifdef CARVE_TEST_SOUNDFONT
    // A SoundFont player, whose font is the generator's rather than its
    // tree's: carve-core makes its own source from it (setSoundFontSource).
    model::Song soundFontSong()
    {
        using namespace model;
        auto song = Song::create ("SoundFont");
        song.setTempo (120.0, nullptr);
        auto player = song.addGenerator ("Piano", Generator::soundFontType, nullptr);
        player.setSoundFontFile (juce::File (CARVE_TEST_SOUNDFONT), nullptr);
        auto pattern = player.createPattern (nullptr, 8.0);
        for (int step = 0; step < 16; ++step)
            pattern.addNote (step * 0.5, 0.4, 48 + (step * 5) % 24, 100, nullptr);
        song.getPlaylist().addClip (player, pattern, 0.0, nullptr);
        return song;
    }
   #endif

    int checkSong (te::Engine& engine, const model::Song& original, const juce::String& name)
    {
        std::cout << name << "\n";
        int failures = 0;
        auto check = [&failures] (const juce::String& what, bool ok)
        {
            std::cout << (ok ? "  ok     " : "  FAILED ") << what << "\n";
            if (! ok)
                ++failures;
        };

        // An Edit of the song only to find its length and its generators'
        // tracks; each render makes its own.
        const model::Song& song = original;
        auto edit = te::Edit::createSingleTrackEdit (engine);
        sync::syncSongToEdit (song, *edit);

        // Same within the 32-bit float file's rounding of what differs by a
        // float summed in another order (-130 dB down), as the playback check.
        using TracksOf = std::function<juce::BigInteger (te::Edit&)>;
        auto compare = [&] (const juce::String& what, te::TimeRange range, const TracksOf& tracks, bool master)
        {
            const auto byTracktion = render (engine, song, range, tracks, master, false);
            const auto byCore = render (engine, song, range, tracks, master, true);
            float apart = 0.0f;
            const int length = std::min (byTracktion.audio.getNumSamples(), byCore.audio.getNumSamples());
            for (int ch = 0; ch < 2; ++ch)
                for (int s = 0; s < length; ++s)
                    apart = std::max (apart, std::abs (byTracktion.audio.getSample (ch, s) - byCore.audio.getSample (ch, s)));
            const auto peak = byCore.audio.getMagnitude (0, byCore.audio.getNumSamples());
            // CARVE_CORE_EXPORT_DUMP=<folder> keeps both files, to compare.
            if (const auto* dump = std::getenv ("CARVE_CORE_EXPORT_DUMP"))
                for (const auto& [rendered, engineName] : { std::pair<const Rendered*, const char*> { &byTracktion, "tracktion" },
                                                            std::pair<const Rendered*, const char*> { &byCore, "carve-core" } })
                {
                    const auto file = juce::File (juce::String (dump)).getChildFile (name + " - " + what + " - " + engineName + ".wav");
                    file.deleteFile();
                    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
                    const auto options = juce::AudioFormatWriterOptions().withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (32)
                                             .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
                    if (auto writer = juce::WavAudioFormat().createWriterFor (stream, options))
                        writer->writeFromAudioSampleBuffer (rendered->audio, 0, rendered->audio.getNumSamples());
                }
            check (what + ": by carve-core (" + (byCore.byCore ? "yes" : "no: " + byCore.error) + "), "
                       + juce::String (byCore.audio.getNumSamples()) + " samples against "
                       + juce::String (byTracktion.audio.getNumSamples()) + ", " + juce::String (toDb (apart), 1)
                       + " dBFS apart, peak " + juce::String (toDb (peak), 1) + " dBFS ("
                       + juce::String (byCore.seconds, 2) + " s against " + juce::String (byTracktion.seconds, 2) + " s)",
                   byCore.byCore && byCore.error.isEmpty() && byTracktion.error.isEmpty()
                       && byCore.audio.getNumSamples() == byTracktion.audio.getNumSamples() && apart < 1.0e-6f);
        };

        const TracksOf everything = [] (te::Edit& e) { return te::toBitSet (te::getAllTracks (e)); };
        const auto length = std::min (edit->getLength().inSeconds() + 1.0, 30.0);
        compare ("the mix", { te::TimePosition(), te::TimePosition::fromSeconds (length) }, everything, true);
        // From inside notes, which both strike again where the range starts.
        compare ("the mix from the middle", { te::TimePosition::fromSeconds (length / 3.0), te::TimePosition::fromSeconds (length * 2.0 / 3.0) },
                 everything, true);

        // A stem: the track, the returns, no master (ExportComponent's).
        for (const auto& generator : song.getSoundingGenerators())
        {
            auto* track = sync::findGeneratorTrack (*edit, generator.getId());
            if (track == nullptr || track->getOutput().getDestinationTrack() != nullptr)
                continue;
            const TracksOf stem = [id = generator.getId()] (te::Edit& e)
            {
                const auto all = te::getAllTracks (e);
                juce::BigInteger bits;
                for (int i = 0; i < all.size(); ++i)
                    if (sync::isReturnTrack (*all[i]) || all[i] == sync::findGeneratorTrack (e, id))
                        bits.setBit (i);
                return bits;
            };
            compare ("the stem of " + generator.getName(), { te::TimePosition(), te::TimePosition::fromSeconds (length) }, stem, false);
        }
        return failures;
    }
}

int runCoreExportCheck (te::Engine& engine, const juce::File& songFile)
{
    int failures = 0;
    if (songFile != juce::File())
    {
        auto song = model::Song::loadFromFile (songFile);
        if (! song)
        {
            std::cerr << "Could not parse project file: " << songFile.getFullPathName() << "\n";
            return 1;
        }
        failures += checkSong (engine, *song, songFile.getFileName());
    }
    else
    {
        const auto names = model::sampleSongNames();
        for (int i = 0; i < names.size(); ++i)
            failures += checkSong (engine, model::buildSampleSong (i), names[i]);

        failures += checkSong (engine, mutedLatencySong(), "a limiter on a muted track");
       #ifdef CARVE_TEST_SOUNDFONT
        failures += checkSong (engine, soundFontSong(), "a SoundFont player");
       #endif
    }
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}
#else
int runCoreExportCheck (te::Engine&, const juce::File&)
{
    std::cerr << "--check-core-export needs a build with carve-core (CARVE_RUST_WAVETABLE)\n";
    return 1;
}
#endif

} // namespace carve::test
