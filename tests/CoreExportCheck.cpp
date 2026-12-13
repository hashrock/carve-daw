#include "CoreExportCheck.h"
#include "CoreReferences.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <optional>
#include <set>

#include "model/SampleSongs.h"
#include "model/SongModel.h"

#include "app/RenderJob.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
#include "sync/SongTempo.h"
#include "sync/RenderFile.h"

namespace carve::test
{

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

    using Tracks = std::optional<std::set<juce::String>>;

    // One file as ExportComponent renders it, from a song (with what
    // LiveSync keeps beside it, as the app has). `tracks` as
    // CoreExportRequest's. Through the mastering chain.
    Rendered render (const model::Song& original, juce::Range<double> range, const Tracks& tracks, bool masterPlugins)
    {
        Rendered out;
        model::Song song (original.state.createCopy());
        sync::LiveSync liveSync (song);
        liveSync.setSampleRate (sampleRate);
        pump (20);
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-export-check.wav").getNonexistentSibling();

        sync::CoreExportRequest params;
        params.destFile = file;
        params.sampleRate = sampleRate;
        params.blockSize = blockSize;
        params.time = range;
        params.useMasterPlugins = masterPlugins;
        params.checkNodesForAudio = false;
        params.tracks = tracks;
        params.mastering = true;
        const auto renderFile = sync::startRenderFile (params.destFile);

        const auto started = juce::Time::getMillisecondCounterHiRes();
        auto job = app::RenderJob::create (params, song, out.error);
        if (job == nullptr)
            return out;
        out.byCore = true;

        sync::RenderOutput output;
        output.bitDepth = 32;
        auto thread = job->makeThread ([renderFile, output] (std::function<bool()> shouldStop)
        {
            return sync::finishRenderFile (renderFile, output, std::move (shouldStop));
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

    // Whether the scenarios being checked are the built-in ones, which have
    // references kept (not a song file of the user's).
    bool keyedScenarios = false;

    int checkSong (const model::Song& original, const juce::String& name)
    {
        std::cout << name << "\n";
        int failures = 0;
        auto check = [&failures] (const juce::String& what, bool ok)
        {
            std::cout << (ok ? "  ok     " : "  FAILED ") << what << "\n";
            if (! ok)
                ++failures;
        };

        const model::Song& song = original;

        // Against tracktion's render of the same, as it was kept
        // (CoreReferences.h): the loudness of every 0.1 s within 0.1 dB, the
        // same length. A song file of the user's has none kept.
        const bool keyed = keyedScenarios;
        auto compare = [&] (const juce::String& what, juce::Range<double> range, const Tracks& tracks, bool master)
        {
            const auto byCore = render (song, range, tracks, master);
            const auto key = name + " / " + what;
            const auto peak = byCore.audio.getMagnitude (0, byCore.audio.getNumSamples());
            // CARVE_CORE_EXPORT_DUMP=<folder> keeps the file.
            if (const auto* dump = std::getenv ("CARVE_CORE_EXPORT_DUMP"))
            {
                const auto file = juce::File (juce::String (dump)).getChildFile (name + " - " + what + " - carve-core.wav");
                file.deleteFile();
                std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
                const auto options = juce::AudioFormatWriterOptions().withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (32)
                                         .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
                if (auto writer = juce::WavAudioFormat().createWriterFor (stream, options))
                    writer->writeFromAudioSampleBuffer (byCore.audio, 0, byCore.audio.getNumSamples());
            }
            const auto verdict = keyed ? references::compare (key, byCore.audio) : references::Verdict { false, true, "no reference" };
            check (what + ": by carve-core (" + (byCore.byCore ? "yes" : "no: " + byCore.error) + "), "
                       + verdict.text + ", peak " + juce::String (toDb (peak), 1) + " dBFS ("
                       + juce::String (byCore.seconds, 2) + " s)",
                   byCore.byCore && byCore.error.isEmpty() && byCore.audio.getNumSamples() > 0 && verdict.ok);
            return byCore;
        };

        const Tracks everything;
        const auto length = std::min (sync::songLengthSeconds (song) + 1.0, 30.0);
        const auto mix = compare ("the mix", { 0.0, length }, everything, true);

        // An export from the song's start is the song from its first sample,
        // nothing run before it: renderWithCore's render, sample for sample.
        {
            model::Song copy (song.state.createCopy());
            sync::LiveSync liveSync (copy);
            liveSync.setSampleRate (sampleRate);
            pump (20);
            juce::String error;
            const auto direct = sync::renderWithCore (copy, sampleRate, length, error, true);
            const int n = direct ? std::min (direct->audio.getNumSamples(), mix.audio.getNumSamples()) : 0;
            float apart = n > 0 ? 0.0f : 1.0f;
            for (int ch = 0; ch < 2 && n > 0; ++ch)
                for (int i = 0; i < n; ++i)
                    apart = std::max (apart, std::abs (direct->audio.getSample (ch, i) - mix.audio.getSample (ch, i)));
            check ("the mix is the render from the song's start (" + (direct ? juce::String (toDb (apart), 1) + " dBFS apart"
                                                                             : "no render: " + error)
                       + ")",
                   n > 0 && apart <= 0.0f);
        }
        // From inside notes, which both strike again where the range starts.
        compare ("the mix from the middle", { length / 3.0, length * 2.0 / 3.0 }, everything, true);

        // A stem: the track, the returns, no master (ExportComponent's). Of
        // a track that plays into the master, not a group.
        for (const auto& generator : song.getSoundingGenerators())
        {
            if (song.findGroup (generator.getGroupId()))
                continue;
            compare ("the stem of " + generator.getName(), { 0.0, length },
                     sync::stemTrackIds (song, generator.getId()), false);
        }
        return failures;
    }
}

int runCoreExportCheck (const juce::File& songFile)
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
        failures += checkSong (*song, songFile.getFileName());
    }
    else
    {
        keyedScenarios = true;
        const auto names = model::sampleSongNames();
        for (int i = 0; i < names.size(); ++i)
            failures += checkSong (model::buildSampleSong (i), names[i]);

        failures += checkSong (mutedLatencySong(), "a limiter on a muted track");
       #ifdef CARVE_TEST_SOUNDFONT
        failures += checkSong (soundFontSong(), "a SoundFont player");
       #endif
        references::save();
    }
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}

} // namespace carve::test
