#include "CorePlaybackCheck.h"
#include "CoreReferences.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>

#include "model/GeneratorTypes.h"
#include "model/SampleSongs.h"
#include "model/SongModel.h"

#ifdef CARVE_RUST_WAVETABLE
 #include "app/RenderJob.h"
 #include "plugins/LiveShared.h"
 #include "plugins/MasterAnalyzerKernel.h"
 #include "plugins/ReferencePlayerKernel.h"
 #include "sync/CoreRender.h"
 #include "sync/EditSync.h"
 #include "sync/LiveSync.h"
 #include "sync/EffectChains.h"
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
    constexpr double seconds = 6.0;

    void pump (int ms)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
    }

    double toDb (float x)
    {
        return x > 0.0f ? 20.0 * std::log10 ((double) x) : -999.0;
    }

    // The largest difference between `a` and `b` over [from, to).
    float largestDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int to)
    {
        float most = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int s = from; s < to; ++s)
                most = std::max (most, std::abs (a.getSample (ch, s) - b.getSample (ch, s)));
        return most;
    }

    // What happens during a pass, before each block: the block's index, the
    // playback and the song the pass plays (its own copy, to edit).
    using During = std::function<void (int block, sync::CorePlayback&, model::Song&)>;

    // The Edit the pass running now plays, for a During that renders it.
    te::Edit* editPlaying = nullptr;

    // The first `seconds` of `edit`'s mix exported through carve-core at
    // `rate`, as the Export window does (app::RenderJob); empty on a failure.
    juce::AudioBuffer<float> exportWithCore (te::Edit& edit, const model::Song& song, double rate, double length)
    {
        auto& engine = edit.engine;
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-playback-export.wav").getNonexistentSibling();
        te::Edit::ScopedRenderStatus status (edit, true);
        te::Renderer::Parameters params (edit);
        params.destFile = file;
        params.audioFormat = engine.getAudioFileFormatManager().getDefaultFormat();
        params.bitDepth = 32;
        params.sampleRateForAudio = rate;
        params.blockSizeForAudio = blockSize;
        params.time = { te::TimePosition(), te::TimePosition::fromSeconds (length) };
        params.usePlugins = true;
        params.useMasterPlugins = true;
        params.checkNodesForAudio = false;
        params.tracksToDo = te::toBitSet (te::getAllTracks (edit));
        const auto preroll = sync::applyPreroll (params);
        juce::String error;
        auto job = app::RenderJob::create (params, song, error);
        juce::AudioBuffer<float> out;
        if (job == nullptr)
            return out;
        sync::RenderOutput output;
        output.bitDepth = 32;
        auto thread = job->makeThread ([preroll, output] (std::function<bool()> shouldStop)
        {
            return sync::finishPreroll (preroll, output, std::move (shouldStop));
        });
        thread->startThread();
        while (! thread->hasFinished())
            pump (5);
        const bool failed = job->getError().isNotEmpty() || thread->getAfterRenderError().isNotEmpty();
        thread.reset();
        job.reset();
        juce::WavAudioFormat wav;
        if (std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (file.createInputStream().release(), true));
            reader != nullptr && ! failed)
        {
            out.setSize (2, (int) reader->lengthInSamples);
            reader->read (&out, 0, (int) reader->lengthInSamples, 0, true, true);
        }
        file.deleteFile();
        return out;
    }

    struct Pass
    {
        juce::AudioBuffer<float> audio;
        int reloads = 0;
        double firstLoadMs = 0.0;       // the UI thread's wait for the first load
        double slowestReloadMs = 0.0;   // and for the slowest after an edit
        bool tracktionStayedAway = true;
        juce::String error;
    };

    // One playback of `original` from its start, as the app plays it: an
    // Edit kept in step by EditSync, its tracktion graph freed, carve-core
    // playing its plugins and handed the song again after each edit. Or,
    // not `rolling`, the same with the transport stopped.
    Pass play (te::Engine& engine, te::HostedAudioDeviceInterface& hosted, const model::Song& original, int blocks,
               const During& during, bool rolling = true)
    {
        Pass pass;
        model::Song song (original.state.createCopy());
        auto edit = te::Edit::createSingleTrackEdit (engine);
        // As MainComponent keeps them: what carve-core plays from beside the
        // song filled first, the Edit's shells then playing from it.
        sync::LiveSync liveSync (song);
        liveSync.setSampleRate (engine.getDeviceManager().getSampleRate());
        sync::EditSync editSync (song, *edit);
        pump (20);
        sync::flushSamplerLoads (*edit, song);
        edit->getTransport().freePlaybackContext();

        auto playback = sync::CorePlayback::start (engine.getDeviceManager().deviceManager, pass.error);
        if (playback == nullptr)
            return pass;
        editPlaying = edit.get();

        juce::String error;
        editSync.onEditChanged = [&]
        {
            ++pass.reloads;
            const auto started = juce::Time::getMillisecondCounterHiRes();
            liveSync.flush();
            if (! playback->load (song, error))
                pass.error = error;
            pass.slowestReloadMs = std::max (pass.slowestReloadMs, juce::Time::getMillisecondCounterHiRes() - started);
        };
        const auto loading = juce::Time::getMillisecondCounterHiRes();
        if (! playback->load (song, pass.error))
            return pass;
        pass.firstLoadMs = juce::Time::getMillisecondCounterHiRes() - loading;

        if (rolling)
            playback->play();
        pass.audio.setSize (2, blocks * blockSize);
        juce::AudioBuffer<float> audio (2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b)
        {
            if (during)
                during (b, *playback, song);
            audio.clear();
            hosted.processBlock (audio, midi);
            for (int ch = 0; ch < 2; ++ch)
                pass.audio.copyFrom (ch, b * blockSize, audio, ch, 0, blockSize);
            // The message loop turns between blocks, as the app's does
            // between audio callbacks.
            if ((b & 7) == 0)
                pump (1);
            if (edit->getCurrentPlaybackContext() != nullptr)
                pass.tracktionStayedAway = false;
        }
        playback.reset();
        editPlaying = nullptr;
        return pass;
    }

    // The app's monitors at the master's end (sync::Listening::monitors),
    // played from the Shared the windows read: in A the mix passes the
    // reference player untouched and the analyzer measures it; in B the
    // reference plays instead of the mix.
    int checkMonitors (te::Engine& engine, te::HostedAudioDeviceInterface& hosted, const model::Song& song,
                       const juce::AudioBuffer<float>& plain, int blocks)
    {
        int failures = 0;
        auto check = [&] (const juce::String& what, bool ok)
        {
            std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << what << "\n";
            failures += ok ? 0 : 1;
        };
        using plugins::LiveShared;
        auto reference = LiveShared::obtain<plugins::ReferencePlayerKernel> (LiveShared::effectKey (sync::referencePlayerEffectId));
        auto analyzer = LiveShared::obtain<plugins::MasterAnalyzerKernel> (LiveShared::effectKey (sync::masterAnalyzerEffectId));
        const During monitored = [] (int b, sync::CorePlayback& p, model::Song& s)
        {
            juce::String e;
            if (b == 0)
                p.load (s, e, { std::nullopt, true, true });
        };
        const int length = blocks * blockSize;

        reference->listening = false;
        analyzer->momentary = -INFINITY;
        const auto a = play (engine, hosted, song, blocks, monitored);
        const auto aApart = largestDifference (a.audio, plain, 0, length);
        const double momentary = analyzer->momentary;
        check ("with the monitors at the master's end, A is the mix (" + juce::String (toDb (aApart), 1)
                   + " dBFS apart) and the analyzer measures it (" + juce::String (momentary, 1) + " LUFS momentary)",
               a.error.isEmpty() && aApart == 0.0f && std::isfinite (momentary));

        // B: a 220 Hz tone as the reference, from the song's start.
        auto audio = std::make_shared<plugins::ReferencePlayerKernel::Audio>();
        audio->sampleRate = sampleRate;
        audio->samples.setSize (2, length);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < length; ++i)
                audio->samples.setSample (ch, i, 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * i / sampleRate));
        auto program = std::make_shared<plugins::ReferencePlayerKernel::Program>();
        program->sampleRate = sampleRate;
        program->placed.push_back ({ 0, length, 0, audio });
        reference->program.publish (program);
        reference->matched = false;
        reference->trimDb = 0.0f;
        reference->listening = true;
        const auto b = play (engine, hosted, song, blocks, monitored);
        reference->listening = false;
        reference->program.publish (nullptr);

        // The second half, past the crossfade: the tone, at one gain, as
        // late as the playback's latency.
        const auto& tone = audio->samples;
        double gain = 0.0;
        int lag = 0;
        for (int shift = 0; shift <= 4096; ++shift)
        {
            double dot = 0.0, power = 0.0;
            for (int i = length / 2; i < length; ++i)
            {
                dot += b.audio.getSample (0, i) * tone.getSample (0, i - shift);
                power += tone.getSample (0, i - shift) * tone.getSample (0, i - shift);
            }
            if (power > 0.0 && dot / power > gain)
                gain = dot / power, lag = shift;
        }
        float residual = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = length / 2; i < length; ++i)
                residual = std::max (residual, std::abs (b.audio.getSample (ch, i) - (float) gain * tone.getSample (ch, i - lag)));
        check ("in B the reference plays instead of the mix (at " + juce::String (juce::Decibels::gainToDecibels (gain), 1)
                   + " dB, " + juce::String (lag) + " samples later, the rest " + juce::String (toDb (residual), 1) + " dBFS)",
               b.error.isEmpty() && gain > 0.1 && residual < 1.0e-3f);
        return failures;
    }

    // Whether the songs being checked are the built-in ones, which have
    // references kept (not a song file of the user's).
    bool keyedScenarios = false;

    int checkSong (te::Engine& engine, te::HostedAudioDeviceInterface& hosted, const model::Song& song, const juce::String& name)
    {
        int failures = 0;
        auto check = [&] (const juce::String& what, bool ok)
        {
            std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << what << "\n";
            failures += ok ? 0 : 1;
        };
        std::cout << name << "\n";

        const int blocks = (int) std::ceil (seconds * sampleRate / blockSize);
        const int length = blocks * blockSize;

        const auto plain = play (engine, hosted, song, blocks, {});
        if (plain.error.isNotEmpty() || plain.audio.getNumSamples() != length)
        {
            check ("played (" + plain.error + ")", false);
            return failures;
        }
        const auto peak = plain.audio.getMagnitude (0, length);
        // Against tracktion playing it, as it was kept (CoreReferences.h):
        // the loudness of every 0.1 s within 0.1 dB. carve-core's playback
        // started on the same sample as tracktion's (0 samples later).
        check ("plays something (peak " + juce::String (toDb (peak), 1) + " dBFS)", peak > 1.0e-4f);
        if (keyedScenarios)
        {
            const auto key = "playback / " + name;
            const auto verdict = references::compare (key, plain.audio);
            check ("tracktion's playback, as kept: " + verdict.text, verdict.found && verdict.ok);
        }
        check ("tracktion's playback graph stayed away", plain.tracktionStayedAway);
        failures += checkMonitors (engine, hosted, song, plain.audio, blocks);

        // An external plugin may not play the same twice (-130 dB, say):
        // what a swap may move the output by is what playing it again does.
        const auto again = play (engine, hosted, song, blocks, {});
        const auto noise = largestDifference (again.audio, plain.audio, 0, length);

        // The same song handed over again every half second: the swaps keep
        // every instrument and effect, so not a sample moves.
        const auto reloaded = play (engine, hosted, song, blocks, [] (int b, sync::CorePlayback& p, model::Song& s)
        {
            if (b > 0 && b % 47 == 0)
            {
                juce::String e;
                p.load (s, e);
            }
        });
        const auto swapped = largestDifference (reloaded.audio, plain.audio, 0, length);
        check ("the same song handed over while it plays changes no sample (" + juce::String (blocks / 47) + " swaps, "
                   + juce::String (toDb (swapped), 1) + " dBFS apart; played again, " + juce::String (toDb (noise), 1) + ")",
               reloaded.error.isEmpty() && swapped <= noise);

        // Mix Check while it plays: an analysis of the song set up and run
        // on an Edit of its own (MixCheckWindow) shares carve-core's host
        // with the playback, and must not touch what plays -- nor must the
        // swaps after it.
        std::unique_ptr<te::Edit> checkEdit;
        std::unique_ptr<sync::CoreAnalysis> analysis;
        juce::String analysisError;
        const auto checked = play (engine, hosted, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song& s)
        {
            if (b == 20)
            {
                checkEdit = te::Edit::createSingleTrackEdit (engine, te::Edit::forRendering);
                sync::setMasteringActive (*checkEdit, true);
                sync::syncSongToEdit (s, *checkEdit);
                sync::flushSamplerLoads (*checkEdit, s);
                analysis = sync::CoreAnalysis::prepare (s, sampleRate, analysisError, sync::isMasteringActive (*checkEdit));
                if (analysis != nullptr && ! analysis->run (analysisError))
                    analysisError = "no report: " + analysisError;
            }
            if (b > 20 && b % 47 == 0)
            {
                juce::String e;
                p.load (s, e);
            }
        });
        analysis.reset();
        checkEdit.reset();
        const auto checkedApart = largestDifference (checked.audio, plain.audio, 0, length);
        check ("a mix analysis set up and run while it plays changes no sample (" + juce::String (toDb (checkedApart), 1)
                   + " dBFS apart" + (analysisError.isEmpty() ? juce::String() : "; " + analysisError) + ")",
               checked.error.isEmpty() && analysisError.isEmpty() && checkedApart <= noise);

        // Suspended for a render (an export or a bounce takes the Edit's
        // plugins): silent and stopped from then on, and playing again once
        // let go.
        const int suspendAt = 10, resumeAt = 40;
        double heldAt = -1.0;
        const auto suspended = play (engine, hosted, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
        {
            if (b == suspendAt)
                p.setSuspended (true);
            if (b == resumeAt)
            {
                heldAt = p.getPosition();
                p.setSuspended (false);
                p.play();
            }
        });
        const auto whileSuspended = suspended.audio.getMagnitude (suspendAt * blockSize, (resumeAt - suspendAt) * blockSize);
        const auto afterResume = suspended.audio.getMagnitude (resumeAt * blockSize, length - resumeAt * blockSize);
        check ("suspended for a render, it is silent and stays where it was (" + juce::String (toDb (whileSuspended), 1)
                   + " dBFS, at " + juce::String (heldAt, 3) + " s), and plays again after ("
                   + juce::String (toDb (afterResume), 1) + " dBFS)",
               suspended.error.isEmpty() && whileSuspended == 0.0f && heldAt > 0.0
                   && heldAt <= suspendAt * blockSize / sampleRate && afterResume > 1.0e-3f);

        // An export through carve-core while suspended, at another rate than
        // playback's: the plugins it shares with playback are left as
        // playback had them (initialised, at playback's rate, started over),
        // so playing on sounds as it does after an export at playback's own
        // rate; and the file is the one an Edit nobody plays gives.
        constexpr double exportRate = 44100.0;
        auto exportWhileSuspended = [&] (double rate, juce::AudioBuffer<float>& file)
        {
            return play (engine, hosted, song, blocks, [&, rate] (int b, sync::CorePlayback& p, model::Song& s)
            {
                if (b == suspendAt)
                {
                    p.setSuspended (true);
                    file = exportWithCore (*editPlaying, s, rate, 2.0);
                }
                if (b == resumeAt)
                {
                    p.setSuspended (false);
                    p.play();
                }
            });
        };
        juce::AudioBuffer<float> exportedWhilePlaying, exportedAtPlaybackRate;
        const auto exported = exportWhileSuspended (exportRate, exportedWhilePlaying);
        const auto exportedSameRate = exportWhileSuspended (sampleRate, exportedAtPlaybackRate);
        // The same exports from an Edit nobody plays.
        auto exportAlone = [&] (double rate)
        {
            model::Song copy (song.state.createCopy());
            auto quiet = te::Edit::createSingleTrackEdit (engine);
            sync::EditSync quietSync (copy, *quiet);
            pump (20);
            sync::flushSamplerLoads (*quiet, copy);
            return exportWithCore (*quiet, copy, rate, 2.0);
        };
        auto fileApart = [] (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
        {
            return a.getNumSamples() > 0 && a.getNumSamples() == b.getNumSamples()
                       ? largestDifference (a, b, 0, a.getNumSamples()) : 1.0f;
        };
        const auto alone = exportAlone (sampleRate);
        const auto otherRateApart = fileApart (exportedWhilePlaying, exportAlone (exportRate));
        const auto sameRateApart = fileApart (exportedAtPlaybackRate, alone);

        // What is heard is what is exported: the export's two seconds are the
        // playback's, sample for sample, once the playback's latency is
        // allowed for (the export leaves it out).
        int heardLag = 0;
        float heardApart = 1.0f;
        if (alone.getNumSamples() > 0)
            for (int lag = 0; lag <= 8192; ++lag)
            {
                const int n = std::min (alone.getNumSamples(), length - lag);
                float most = 0.0f;
                for (int ch = 0; ch < 2 && most < heardApart; ++ch)
                    for (int i = 0; i < n && most < heardApart; ++i)
                        most = std::max (most, std::abs (alone.getSample (ch, i) - plain.audio.getSample (ch, i + lag)));
                if (most < heardApart)
                    heardApart = most, heardLag = lag;
            }
        // An export starts its plugins early (RenderPreroll.h): an LFO that
        // runs on its own is somewhere else in its cycle by the song's start.
        // Where the samples differ, the loudness of every 0.1 s still agrees.
        double loudnessApart = 0.0;
        for (int from = 0; from + 4800 <= std::min (alone.getNumSamples(), length - heardLag); from += 4800)
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto ours = plain.audio.getRMSLevel (ch, from + heardLag, 4800);
                const auto theirs = alone.getRMSLevel (ch, from, 4800);
                if (ours > 1.0e-4f || theirs > 1.0e-4f)
                    loudnessApart = std::max (loudnessApart, std::abs (toDb (ours) - toDb (theirs)));
            }
        const bool sampleForSample = heardApart <= std::max (noise, 1.0e-6f);
        check ("playing it sounds as its export (" + juce::String (heardLag) + " samples later, then "
                   + juce::String (toDb (heardApart), 1) + " dBFS apart"
                   + (sampleForSample ? juce::String() : ", the loudness of every 0.1 s within "
                                                            + juce::String (loudnessApart, 2) + " dB")
                   + ")",
               alone.getNumSamples() > 0 && (sampleForSample || loudnessApart <= 0.5));

        const auto playedOnApart = largestDifference (exported.audio, exportedSameRate.audio, resumeAt * blockSize, length);
        check ("exports while suspended are the files from an Edit nobody plays (at "
                   + juce::String (exportRate / 1000.0, 1) + " kHz " + juce::String (toDb (otherRateApart), 1) + " dBFS apart, at "
                   + juce::String (sampleRate / 1000.0, 1) + " kHz " + juce::String (toDb (sameRateApart), 1)
                   + " dBFS), and playing on after either is the same (" + juce::String (toDb (playedOnApart), 1) + " dBFS apart)",
               exported.error.isEmpty() && exportedSameRate.error.isEmpty() && otherRateApart <= noise
                   && sameRateApart <= noise && playedOnApart <= noise);

        // A fader moved mid-song, through the model as the mixer moves it:
        // heard once EditSync has passed it on, and not before. (Heard, not
        // 12 dB quieter: a limiter on the master takes some of it back.)
        const int moveAt = blocks / 2;
        const auto moved = play (engine, hosted, song, blocks, [moveAt] (int b, sync::CorePlayback&, model::Song& s)
        {
            if (b == moveAt)
                for (auto generator : s.getGenerators())
                    generator.setVolumeDb (generator.getVolumeDb() - 12.0f, nullptr);
        });
        const auto before = largestDifference (moved.audio, plain.audio, 0, moveAt * blockSize);
        const auto after = largestDifference (moved.audio, plain.audio, moveAt * blockSize, length);
        check ("a fader moved while it plays: the same before (" + juce::String (toDb (before), 1) + " dBFS apart), quieter after ("
                   + juce::String (toDb (after), 1) + " dBFS apart, " + juce::String (moved.reloads) + " reloads, the slowest "
                   + juce::String (moved.slowestReloadMs, 1) + " ms; the first load " + juce::String (moved.firstLoadMs, 1) + " ms)",
               moved.error.isEmpty() && before == 0.0f && after > 1.0e-3f && moved.reloads > 0);

        // The playhead is what is heard: the effects' latency behind what has
        // been rendered, held at the start until the start is heard.
        int latency = -1;
        double worstLag = 0.0;
        const auto lagging = play (engine, hosted, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
        {
            latency = p.getLatencySamples();
            const auto expected = std::max (0, b * blockSize - latency) / sampleRate;
            worstLag = std::max (worstLag, std::abs (p.getPosition() - expected));
        });
        check ("the playhead lags what is rendered by the latency (" + juce::String (latency) + " samples; off by at most "
                   + juce::String (worstLag * sampleRate, 1) + ")",
               lagging.error.isEmpty() && latency >= 0 && worstLag * sampleRate < 0.5);

        // A loop over the second second: the playhead never leaves it.
        double lowest = 1.0e9, highest = -1.0;
        const auto looped = play (engine, hosted, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
        {
            if (b == 0)
            {
                p.setLoop (true, 1.0, 2.0);
                p.setPosition (1.0);
            }
            else if (b > 1)
            {
                const auto at = p.getPosition();
                lowest = std::min (lowest, at);
                highest = std::max (highest, at);
            }
        });
        check ("a loop from 1 s to 2 s keeps the playhead inside it (" + juce::String (lowest, 3) + " to "
                   + juce::String (highest, 3) + " s)",
               looped.error.isEmpty() && lowest >= 1.0 && highest < 2.0 && highest > 1.9);

        // A key played live into the first generator, as a keyboard plays it
        // (MidiInputController): heard whether the song plays or not, from
        // the block it went down in, and let go when it is released.
        const auto generators = song.getSoundingGenerators();
        if (generators.empty())
            return failures;
        const auto generatorId = generators.front().getId();
        const auto key = generators.front().getTypeInfo().typingHomeNote;
        const int downAt = 4, upAt = (int) (1.0 * sampleRate / blockSize);
        auto keyed = [&] (int b, sync::CorePlayback& p, model::Song&)
        {
            if (b == downAt && ! p.playLive (generatorId, key, 100))
                std::cout << "  (no track for " << generatorId << ")\n";
            if (b == upAt)
                p.playLive (generatorId, key, 0);
        };
        const auto unkeyed = play (engine, hosted, song, blocks, {}, false);
        // Stopped, nothing sounds: not an audio clip under the playhead either.
        const auto stoppedPeak = unkeyed.audio.getMagnitude (0, length);
        check ("nothing sounds while it is stopped (peak " + juce::String (toDb (stoppedPeak), 1) + " dBFS)",
               unkeyed.error.isEmpty() && stoppedPeak < 1.0e-6f);
        const auto stoppedKey = play (engine, hosted, song, blocks, keyed, false);
        const auto heldPeak = stoppedKey.audio.getMagnitude (downAt * blockSize, (upAt - downAt) * blockSize);
        const auto lastSecond = stoppedKey.audio.getMagnitude (length - (int) sampleRate, (int) sampleRate);
        check ("a key played while it is stopped sounds from its block (" + juce::String (toDb (heldPeak), 1)
                   + " dBFS) and ends after its release (" + juce::String (toDb (lastSecond), 1) + " dBFS in the last second)",
               stoppedKey.error.isEmpty() && largestDifference (stoppedKey.audio, unkeyed.audio, 0, downAt * blockSize) == 0.0f
                   && heldPeak > 1.0e-3f && lastSecond < heldPeak * 0.1f);
        // Meters: what the master's shows is the loudest sample the device
        // was given, to the bit, and every sounding generator's moves. Two
        // readers of the master each see every peak.
        float masterPeak = 0.0f, otherReader = 0.0f;
        std::map<juce::String, float> generatorPeaks;
        const int otherReaderKey = 0;
        const auto metered = play (engine, hosted, song, blocks, [&] (int, sync::CorePlayback& p, model::Song&)
        {
            if (auto peaks = p.takePeaks ("master", &masterPeak))
                masterPeak = std::max ({ masterPeak, peaks->first, peaks->second });
            if (auto peaks = p.takePeaks ("master", &otherReaderKey))
                otherReader = std::max ({ otherReader, peaks->first, peaks->second });
            for (const auto& g : generators)
                if (auto peaks = p.takePeaks (g.getId(), &generatorPeaks))
                    generatorPeaks[g.getId()] = std::max ({ generatorPeaks[g.getId()], peaks->first, peaks->second });
        });
        // Each look takes the blocks before it: the last block is never taken.
        const auto outputPeak = metered.audio.getMagnitude (0, (blocks - 1) * blockSize);
        const auto movingMeters = std::count_if (generatorPeaks.begin(), generatorPeaks.end(), [] (const auto& p) { return p.second > 0.0f; });
        check ("the master's meter peaks where the output does (" + juce::String (toDb (masterPeak), 2) + " against "
                   + juce::String (toDb (outputPeak), 2) + " dBFS; the other reader " + juce::String (toDb (otherReader), 2)
                   + "), and the meters of " + juce::String ((int) movingMeters) + " of " + juce::String ((int) generatorPeaks.size())
                   + " generators move (the others are silent so far)",
               metered.error.isEmpty() && juce::exactlyEqual (masterPeak, outputPeak) && juce::exactlyEqual (otherReader, masterPeak)
                   && movingMeters > 0);

        const auto playingKey = play (engine, hosted, song, blocks, keyed);
        const auto keyBefore = largestDifference (playingKey.audio, plain.audio, 0, downAt * blockSize);
        const auto keyAfter = largestDifference (playingKey.audio, plain.audio, downAt * blockSize, length);
        check ("a key played while it plays joins the song from its block (" + juce::String (toDb (keyAfter), 1) + " dBFS apart after)",
               playingKey.error.isEmpty() && keyBefore == 0.0f && keyAfter > 1.0e-3f);
        return failures;
    }

    // Notes, clips and patterns deleted while they sound must end (what
    // --check-note-offs held tracktion's playback to before, a spy on the
    // track's MIDI; here, by ear):
    // three placements of one pattern with one note of three beats, and the
    // edit made a beat in. A note left on would sound in the quarter beat
    // before the next placement, where the control is silent.
    int checkNoteOffs (te::Engine& engine, te::HostedAudioDeviceInterface& hosted)
    {
        int failures = 0;
        std::cout << "Notes ended by an edit while they sound\n";

        auto song = model::Song::create ("note-offs");
        auto generator = song.addGenerator ("Bass", model::Generator::synthType, nullptr);
        auto pattern = generator.addPattern ("P", 4.0, nullptr);
        pattern.addNote (0.0, 3.0, 60, 100, nullptr);
        auto playlist = song.getPlaylist();
        for (const auto beat : { 0.0, 4.0, 8.0 })
            playlist.addClip (generator, pattern, beat, nullptr);

        const double beat = 60.0 / song.getTempo();
        const int editAt = (int) (beat * sampleRate / blockSize);
        const int quietFrom = (int) (3.6 * beat * sampleRate), quietTo = (int) (3.95 * beat * sampleRate);
        const int blocks = quietTo / blockSize + 2;

        struct Scenario
        {
            const char* title;
            std::function<void (model::Song&)> edit;
            bool heldOn = false;   // the note made to last into the window: heard there
        };
        const Scenario scenarios[] = {
            { "the check hears a note left on: one made to last the placement", [] (model::Song& s)
              {
                  auto p = s.getGenerators()[0].getPatterns()[0];
                  p.removeNote (p.getNotes()[0], nullptr);
                  p.addNote (0.0, 4.0, 60, 100, nullptr);
              }, true },
            { "control: nothing deleted, the note ends on its own", [] (model::Song&) {} },
            { "the sounding note deleted", [] (model::Song& s)
              {
                  auto p = s.getGenerators()[0].getPatterns()[0];
                  p.removeNote (p.getNotes()[0], nullptr);
              } },
            { "the sounding note replaced by another pitch", [] (model::Song& s)
              {
                  auto p = s.getGenerators()[0].getPatterns()[0];
                  p.removeNote (p.getNotes()[0], nullptr);
                  p.addNote (0.0, 3.0, 62, 100, nullptr);
              } },
            { "the sounding clip deleted, the first of three", [] (model::Song& s)
              {
                  auto l = s.getPlaylist();
                  l.removeClip (l.getClips()[0], nullptr);
              } },
            { "the last clip deleted while the first sounds", [] (model::Song& s)
              {
                  auto l = s.getPlaylist();
                  l.removeClip (l.getClips()[2], nullptr);
              } },
            { "the pattern and every clip of it deleted", [] (model::Song& s)
              {
                  auto g = s.getGenerators()[0];
                  g.addPattern ("Other", 4.0, nullptr);   // a generator keeps at least one
                  auto p = g.getPatterns()[0];
                  auto l = s.getPlaylist();
                  for (const auto& clip : l.getClips())
                      if (clip.getPatternId() == p.getId())
                          l.removeClip (clip, nullptr);
                  g.removePattern (p, nullptr);
              } },
        };

        for (const auto& scenario : scenarios)
        {
            const auto pass = play (engine, hosted, song, blocks, [&] (int b, sync::CorePlayback&, model::Song& s)
            {
                if (b == editAt)
                    scenario.edit (s);
            });
            if (pass.error.isNotEmpty() || pass.audio.getNumSamples() < quietTo)
            {
                std::cout << "  FAILED " << scenario.title << " (" << pass.error << ")\n";
                ++failures;
                continue;
            }
            const auto sounding = pass.audio.getMagnitude (editAt * blockSize - blockSize, blockSize);
            const auto left = pass.audio.getMagnitude (quietFrom, quietTo - quietFrom);
            const bool ok = sounding > 1.0e-3f && (scenario.heldOn ? left > 1.0e-3f : left < 1.0e-4f);
            std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << scenario.title << " (sounding "
                      << juce::String (toDb (sounding), 1) << " dBFS before the edit, "
                      << juce::String (toDb (left), 1) << " dBFS before the next placement)\n";
            failures += ok ? 0 : 1;
        }
        return failures;
    }
}

int runCorePlaybackCheck (te::Engine& engine, const juce::File& songFile)
{
    auto& hosted = engine.getDeviceManager().getHostedAudioDeviceInterface();
    te::HostedAudioDeviceInterface::Parameters parameters;
    parameters.sampleRate = sampleRate;
    parameters.blockSize = blockSize;
    parameters.inputChannels = 0;
    parameters.outputChannels = 2;
    hosted.initialise (parameters);

    int failures = 0;
    if (songFile != juce::File())
    {
        auto song = model::Song::loadFromFile (songFile);
        if (! song)
        {
            std::cerr << "Could not parse project file: " << songFile.getFullPathName() << "\n";
            return 1;
        }
        failures += checkSong (engine, hosted, *song, songFile.getFileName());
    }
    else
    {
        keyedScenarios = true;
        const auto names = model::sampleSongNames();
        for (int i = 0; i < names.size(); ++i)
            failures += checkSong (engine, hosted, model::buildSampleSong (i), names[i]);
        references::save();
    }
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}
int runNoteOffPlaybackChecks (te::Engine& engine)
{
    auto& hosted = engine.getDeviceManager().getHostedAudioDeviceInterface();
    te::HostedAudioDeviceInterface::Parameters parameters;
    parameters.sampleRate = sampleRate;
    parameters.blockSize = blockSize;
    parameters.inputChannels = 0;
    parameters.outputChannels = 2;
    hosted.initialise (parameters);
    const int failures = checkNoteOffs (engine, hosted);
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}
#else
int runCorePlaybackCheck (te::Engine&, const juce::File&)
{
    std::cerr << "--check-core-playback needs a build with carve-core (CARVE_RUST_WAVETABLE)\n";
    return 1;
}
int runNoteOffPlaybackChecks (te::Engine&)
{
    std::cerr << "--check-note-offs needs a build with carve-core (CARVE_RUST_WAVETABLE)\n";
    return 1;
}
#endif

} // namespace carve::test
