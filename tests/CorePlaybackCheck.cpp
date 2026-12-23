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

#include "app/RenderJob.h"
#include "kernels/breakslicer/BreakSlicer.h"
#include "kernels/slate/Slate.h"
#include "kernels/wavetable/WavetableKernel.h"
#include "plugins/GabberKickPlugin.h"
#include "plugins/AcousticDrumsKernel.h"
#include "plugins/CorePlugin.h"
#include "plugins/DrumSynthKernel.h"
#include "plugins/DuckerPlugin.h"
#include "plugins/LiveShared.h"
#include "plugins/NoteMonitorKernel.h"
#include "plugins/PianoKernel.h"
#include "plugins/PluginHost.h"
#include "plugins/MasterAnalyzerKernel.h"
#include "plugins/ReferencePlayerKernel.h"
#include "sync/CoreRender.h"
#include "sync/LiveSync.h"
#include "sync/InstrumentTypes.h"
#include "sync/RenderFile.h"
#include "sync/SongPlugins.h"
#include "sync/TempoMap.h"
#include "ManualAudioDevice.h"
#include "NativeEffectsCheck.h"

namespace carve::test
{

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

    // The first `seconds` of the song's mix exported through carve-core at
    // `rate`, through the mastering chain, as the Export window does
    // (app::RenderJob); empty on a failure.
    juce::AudioBuffer<float> exportWithCore (const model::Song& song, double rate, double length)
    {
        const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-playback-export.wav").getNonexistentSibling();
        sync::CoreExportRequest params;
        params.destFile = file;
        params.sampleRate = rate;
        params.blockSize = blockSize;
        params.time = { 0.0, length };
        params.checkNodesForAudio = false;
        params.mastering = true;
        const auto renderFile = sync::startRenderFile (params.destFile);
        juce::String error;
        auto job = app::RenderJob::create (params, song, error);
        juce::AudioBuffer<float> out;
        if (job == nullptr)
            return out;
        sync::RenderOutput output;
        output.bitDepth = 32;
        auto thread = job->makeThread ([renderFile, output] (std::function<bool()> shouldStop)
        {
            return sync::finishRenderFile (renderFile, output, std::move (shouldStop));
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
        juce::String error;
    };

    // A change to the song, as MainComponent hears one: a reload waits for
    // the message loop to turn (coreSongChanged).
    struct Changed : juce::ValueTree::Listener
    {
        bool pending = false;
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { pending = true; }
        void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override             { pending = true; }
        void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override      { pending = true; }
        void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override              { pending = true; }
    };

    // One playback of `original` from its start, as the app plays it:
    // LiveSync keeping what carve-core plays from beside the song, carve-core
    // playing it and handed the song again after each edit. Or, not
    // `rolling`, the same with the transport stopped. `reloadAtOnce`: an
    // edit is handed over before the next block rather than when the
    // message loop next turns, so what takes it from the tree at once (a
    // hosted Wavetable's choices) and what takes it from the song (a native
    // one's) hear it from the same block. `waitForSingers`: after the song
    // is handed over (first and after each edit), the singers' notes are
    // waited for before the next block, so they arrive at the same block in
    // every pass rather than whenever their workers finish.
    Pass play (ManualAudioDevices& rig, const model::Song& original, int blocks, const During& during, bool rolling = true,
               bool reloadAtOnce = false, bool waitForSingers = false)
    {
        Pass pass;
        model::Song song (original.state.createCopy());
        sync::LiveSync liveSync (song);
        liveSync.setSampleRate (sampleRate);
        pump (20);

        auto playback = sync::CorePlayback::start (rig.getDeviceManager(), pass.error);
        if (playback == nullptr)
            return pass;

        juce::String error;
        Changed changed;
        song.state.addListener (&changed);
        auto reloadIfChanged = [&]
        {
            if (! std::exchange (changed.pending, false))
                return;
            ++pass.reloads;
            const auto started = juce::Time::getMillisecondCounterHiRes();
            liveSync.flush();
            if (! playback->load (song, error))
                pass.error = error;
            if (waitForSingers && ! sync::waitForVoiceRenders (song, 120000))
                pass.error = "the singers' notes were not synthesised in time";
            pass.slowestReloadMs = std::max (pass.slowestReloadMs, juce::Time::getMillisecondCounterHiRes() - started);
        };
        const auto loading = juce::Time::getMillisecondCounterHiRes();
        if (! playback->load (song, pass.error))
            return pass;
        pass.firstLoadMs = juce::Time::getMillisecondCounterHiRes() - loading;
        if (waitForSingers && ! sync::waitForVoiceRenders (song, 120000))
            pass.error = "the singers' notes were not synthesised in time";

        if (rolling)
            playback->play();
        pass.audio.setSize (2, blocks * blockSize);
        juce::AudioBuffer<float> audio (2, blockSize);
        for (int b = 0; b < blocks; ++b)
        {
            if (during)
                during (b, *playback, song);
            if (reloadAtOnce)
                reloadIfChanged();
            audio.clear();
            rig.process (audio);
            for (int ch = 0; ch < 2; ++ch)
                pass.audio.copyFrom (ch, b * blockSize, audio, ch, 0, blockSize);
            // The message loop turns between blocks, as the app's does
            // between audio callbacks.
            if ((b & 7) == 0)
            {
                pump (1);
                reloadIfChanged();
            }
        }
        song.state.removeListener (&changed);
        playback.reset();
        return pass;
    }

    // The app's monitors at the master's end (sync::Listening::monitors),
    // played from the Shared the windows read: in A the mix passes the
    // reference player untouched and the analyzer measures it; in B the
    // reference plays instead of the mix.
    int checkMonitors (ManualAudioDevices& rig, const model::Song& song,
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
        const auto a = play (rig, song, blocks, monitored);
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
        const auto b = play (rig, song, blocks, monitored);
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

    int checkSong (ManualAudioDevices& rig, const model::Song& song, const juce::String& name)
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

        const auto plain = play (rig, song, blocks, {});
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
        failures += checkMonitors (rig, song, plain.audio, blocks);

        // An external plugin may not play the same twice (-130 dB, say):
        // what a swap may move the output by is what playing it again does.
        const auto again = play (rig, song, blocks, {});
        const auto noise = largestDifference (again.audio, plain.audio, 0, length);

        // The same song handed over again every half second: the swaps keep
        // every instrument and effect, so not a sample moves.
        const auto reloaded = play (rig, song, blocks, [] (int b, sync::CorePlayback& p, model::Song& s)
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
        // of its own (MixCheckWindow) shares carve-core's host with the
        // playback, and must not touch what plays -- nor must the swaps
        // after it.
        std::unique_ptr<sync::CoreAnalysis> analysis;
        juce::String analysisError;
        const auto checked = play (rig, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song& s)
        {
            if (b == 20)
            {
                analysis = sync::CoreAnalysis::prepare (s, sampleRate, analysisError, true);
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
        const auto checkedApart = largestDifference (checked.audio, plain.audio, 0, length);
        check ("a mix analysis set up and run while it plays changes no sample (" + juce::String (toDb (checkedApart), 1)
                   + " dBFS apart" + (analysisError.isEmpty() ? juce::String() : "; " + analysisError) + ")",
               checked.error.isEmpty() && analysisError.isEmpty() && checkedApart <= noise);

        // Suspended for a render (an export or a bounce takes the
        // plugins): silent and stopped from then on, and playing again once
        // let go.
        const int suspendAt = 10, resumeAt = 40;
        double heldAt = -1.0;
        const auto suspended = play (rig, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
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
        // rate; and the file is the one with nothing playing gives.
        constexpr double exportRate = 44100.0;
        auto exportWhileSuspended = [&] (double rate, juce::AudioBuffer<float>& file)
        {
            return play (rig, song, blocks, [&, rate] (int b, sync::CorePlayback& p, model::Song& s)
            {
                if (b == suspendAt)
                {
                    p.setSuspended (true);
                    file = exportWithCore (s, rate, 2.0);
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
        // The same exports with nothing playing.
        auto exportAlone = [&] (double rate)
        {
            model::Song copy (song.state.createCopy());
            sync::LiveSync quietSync (copy);
            pump (20);
            return exportWithCore (copy, rate, 2.0);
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
        // Both start the instruments at the song's start, with nothing run
        // before, so most songs agree sample for sample (an LFO that runs on
        // its own is at the same place in its cycle). Some still differ --
        // one of the sample songs does -- and there the loudness of every
        // 0.1 s still agrees.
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
        check ("exports while suspended are the files with nothing playing (at "
                   + juce::String (exportRate / 1000.0, 1) + " kHz " + juce::String (toDb (otherRateApart), 1) + " dBFS apart, at "
                   + juce::String (sampleRate / 1000.0, 1) + " kHz " + juce::String (toDb (sameRateApart), 1)
                   + " dBFS), and playing on after either is the same (" + juce::String (toDb (playedOnApart), 1) + " dBFS apart)",
               exported.error.isEmpty() && exportedSameRate.error.isEmpty() && otherRateApart <= noise
                   && sameRateApart <= noise && playedOnApart <= noise);

        // A fader moved mid-song, through the model as the mixer moves it:
        // heard once the app has handed it on, and not before. (Heard, not
        // 12 dB quieter: a limiter on the master takes some of it back.)
        const int moveAt = blocks / 2;
        const auto moved = play (rig, song, blocks, [moveAt] (int b, sync::CorePlayback&, model::Song& s)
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
        const auto lagging = play (rig, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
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
        const auto looped = play (rig, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song& s)
        {
            if (b == 0)
            {
                const sync::TempoMap tempo (s);
                p.setLoop (true, tempo.beatAt (1.0), tempo.beatAt (2.0));
                p.setPositionBeat (sync::TempoMap (s).beatAt (1.0));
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
        const auto unkeyed = play (rig, song, blocks, {}, false);
        // Stopped, nothing sounds: not an audio clip under the playhead either.
        const auto stoppedPeak = unkeyed.audio.getMagnitude (0, length);
        check ("nothing sounds while it is stopped (peak " + juce::String (toDb (stoppedPeak), 1) + " dBFS)",
               unkeyed.error.isEmpty() && stoppedPeak < 1.0e-6f);
        const auto stoppedKey = play (rig, song, blocks, keyed, false);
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
        const auto metered = play (rig, song, blocks, [&] (int, sync::CorePlayback& p, model::Song&)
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

        const auto playingKey = play (rig, song, blocks, keyed);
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
    int checkNoteOffs (ManualAudioDevices& rig)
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
            const auto pass = play (rig, song, blocks, [&] (int b, sync::CorePlayback&, model::Song& s)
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

    // The singers stopped while they sing must fall silent. What they sing
    // is started by triggers, not keys (sync/TriggerContent.cpp): a UTAU
    // snippet or a Modelled Voice plan plays on to its own end whatever
    // release comes, so the stop has to end it, as tracktion's all-notes-off
    // on a stop did in 0.34. A phrase of three notes, the last long, stopped
    // (or sought away from) at points through it; heard half a second after,
    // for half a second, where the voice still sings when it is left on (the
    // control). Stopped, it is 25 dB below that there: the Modelled Voice's
    // room rings on (60 dB in 2.3 s), a voice singing on is within a few dB.
    int checkSingersStopped (ManualAudioDevices& rig)
    {
        int failures = 0;
        std::cout << "Singers stopped while they sing\n";

        using G = model::Generator;
        const auto bank = writeTestVoicebank();
        struct Singer
        {
            const char* type;
            const char* lyrics[3];   // UTF-8
        };
        const Singer singers[] = {
            { G::utauType, { "\xe3\x81\x8b", "\xe3\x81\x82", "\xe3\x81\x95" } },   // か あ さ
            { G::vocalModelType, { "\xe3\x81\x8b", "\xe3\x81\x82", "\xe3\x81\x95" } },
            { G::vocalModelEnType, { "sing", "a", "song" } },
        };

        // Where it happens, in beats from the song's start (the clip starts
        // at beat 1: notes at 1-2.5, 2.5-3.5 and 5-9).
        struct Scenario
        {
            const char* title;
            double beat;
            double seekTo = -1.0;   // a seek there instead of a stop
            bool stops = true;      // false: the control, left to sing on
            bool keyHeld = false;   // a key played live a moment before, held: it sings on
        };
        const Scenario scenarios[] = {
            { "control: left on, the long note is heard in the window", 7.0, -1.0, false },
            { "stopped just after the first note starts", 1.05 },
            { "stopped mid-phrase, in the first note", 2.0 },
            { "stopped where one note joins the next", 2.5 },
            { "stopped in the lead-in of the long note", 4.95 },
            { "stopped mid-way through the long note", 7.0 },
            { "sought past the clip mid-way through the long note", 7.0, 12.0 },
            { "stopped mid-way through the long note with a key held live: the key sings on", 7.0, -1.0, true, true },
        };

        for (const auto& singer : singers)
        {
            auto song = model::Song::create ("singers-stopped");
            auto generator = song.addGenerator ("Voice", singer.type, nullptr);
            if (generator.isUtau())
                generator.setVoicebankFolder (bank, nullptr);
            auto pattern = generator.addPattern ("P", 8.0, nullptr);
            const double notes[3][3] = { { 0.0, 1.5, 60 }, { 1.5, 1.0, 62 }, { 4.0, 4.0, 64 } };
            for (int i = 0; i < 3; ++i)
                pattern.addNote (notes[i][0], notes[i][1], (int) notes[i][2], 100, nullptr)
                    .setLyric (juce::String (juce::CharPointer_UTF8 (singer.lyrics[i])), nullptr);
            song.getPlaylist().addClip (generator, pattern, 1.0, nullptr);

            const double beat = 60.0 / song.getTempo();
            float leftOn = 0.0f;   // the control's
            for (const auto& scenario : scenarios)
            {
                const int at = (int) (scenario.beat * beat * sampleRate / blockSize);
                const int heardFrom = at * blockSize + (int) (0.5 * sampleRate);
                const int heardTo = heardFrom + (int) (0.5 * sampleRate);
                const int blocks = heardTo / blockSize + 2;
                const auto pass = play (rig, song, blocks, [&] (int b, sync::CorePlayback& p, model::Song&)
                {
                    if (b == at - 4 && scenario.keyHeld)
                        p.playLive (generator.getId(), 57, 100);
                    if (b != at || ! scenario.stops)
                        return;
                    if (scenario.seekTo >= 0.0)
                        p.setPositionBeat (scenario.seekTo);
                    else
                        p.stop();
                }, true, false, true);
                const auto title = juce::String (singer.type) + ": " + scenario.title;
                if (pass.error.isNotEmpty() || pass.audio.getNumSamples() < heardTo)
                {
                    std::cout << "  FAILED " << title << " (" << pass.error << ")\n";
                    ++failures;
                    continue;
                }
                const auto sounding = pass.audio.getMagnitude (at * blockSize - (int) (0.25 * sampleRate), (int) (0.25 * sampleRate));
                const auto left = pass.audio.getMagnitude (heardFrom, heardTo - heardFrom);
                if (! scenario.stops)
                    leftOn = left;
                const bool quiet = scenario.stops && ! scenario.keyHeld;
                const bool ok = sounding > 1.0e-3f && (quiet ? left < leftOn * 0.056f : left > 1.0e-2f);
                std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << title << " (sounding "
                          << juce::String (toDb (sounding), 1) << " dBFS before, "
                          << juce::String (toDb (left), 1) << " dBFS from 0.5 s after)\n";
                failures += ok ? 0 : 1;
            }
        }
        return failures;
    }
}

namespace
{
    // The Ducker, which carve-core plays itself: what its window shows (the
    // gain and how long ago the kick was) reaches its Shared through the
    // meter ring, and a kick note added while it plays ducks from the reload
    // on (the notes are the effect's settings, handed to it as it plays).
    int checkDucker (ManualAudioDevices& rig)
    {
        int failures = 0;
        auto check = [&] (const juce::String& what, bool ok)
        {
            std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << what << "\n";
            failures += ok ? 0 : 1;
        };
        std::cout << "The Ducker while it plays\n";

        auto song = model::Song::create ("ducker");
        auto kick = song.addGenerator ("Kick", model::Generator::gabberKickType, nullptr);
        auto bass = song.addGenerator ("Bass", model::Generator::synthType, nullptr);
        auto kickPattern = kick.addPattern ("K", 4.0, nullptr);
        kickPattern.addNote (0.0, 0.25, 36, 120, nullptr);
        auto bassPattern = bass.addPattern ("B", 4.0, nullptr);
        bassPattern.addNote (0.0, 4.0, 45, 110, nullptr);
        for (const auto beat : { 0.0, 4.0 })
        {
            song.getPlaylist().addClip (kick, kickPattern, beat, nullptr);
            song.getPlaylist().addClip (bass, bassPattern, beat, nullptr);
        }
        // The kick itself silent, so that what is heard is the bass.
        kick.setVolumeDb (-100.0f, nullptr);
        auto ducker = bass.getEffectChain().addEffect (model::Effect::duckerType, nullptr, nullptr);
        if (! song.setDuckerTrigger (ducker, kick.getId(), nullptr))
        {
            check ("the bass's ducker follows the kick", false);
            return failures;
        }

        using plugins::LiveShared;
        const auto shared = LiveShared::obtain<plugins::DuckerKernel> (LiveShared::effectKey (ducker.getId()));
        const double beat = 60.0 / song.getTempo();
        const int blocks = (int) (4.0 * beat * sampleRate / blockSize);

        // The window's readings, a few times a beat. Blocks are played on
        // this thread, so while the message loop turns nothing new reaches
        // the meter ring: the first time the playback's meter timer fires it
        // drains the ring up to the last block played, and the Shared holds
        // that block's report from then on. So the loop is turned until the
        // reading is that block's, however late a slow machine fires the
        // timer (a fixed wait of a few timer periods missed it on CI); a
        // meter that reports the wrong time never gets there and fails. The
        // gain comes in the same report, so the first reading's (the kick
        // still ducking) is the same on any machine too.
        float lowestGain = 1.0f;
        double latestSince = -1.0;
        int readings = 0, exact = 0;
        const auto metered = play (rig, song, blocks, [&] (int b, sync::CorePlayback&, model::Song&)
        {
            if (b == 0 || b % 12 != 0)
                return;
            // How long before the end of the last block played the kick was.
            const auto sinceKick = std::fmod ((double) (b * blockSize) / sampleRate, 4.0 * beat);
            auto isOfLastBlock = [&] { return std::abs (shared->sinceTrigger.load() - sinceKick) < 1.0e-3; };
            // (Once a reading has failed, the rest are not waited for.)
            const auto giveUp = juce::Time::getMillisecondCounterHiRes() + (exact == readings ? 2000.0 : 0.0);
            while (! isOfLastBlock() && juce::Time::getMillisecondCounterHiRes() < giveUp)
                pump (10);
            lowestGain = std::min (lowestGain, shared->currentGain.load());
            latestSince = shared->sinceTrigger.load();
            ++readings;
            exact += isOfLastBlock() ? 1 : 0;
        });
        check ("its window hears of its gain (lowest " + juce::String (lowestGain, 2) + ") and of the kick ("
                   + juce::String (exact) + " of " + juce::String (readings) + " readings of the time since it are of the last block played, the last "
                   + juce::String (latestSince, 3) + " s)",
               metered.error.isEmpty() && readings > 4 && lowestGain < 0.9f && exact == readings);

        // A kick note added a beat in, at beat 2.
        const int editAt = (int) (beat * sampleRate / blockSize);
        const auto plain = play (rig, song, blocks, {});
        const auto edited = play (rig, song, blocks, [&] (int b, sync::CorePlayback&, model::Song& s)
        {
            if (b == editAt)
                s.getGenerators()[0].getPatterns()[0].addNote (2.0, 0.25, 36, 120, nullptr);
        });
        const int at = (int) (2.02 * beat * sampleRate), to = (int) (2.08 * beat * sampleRate);
        const auto before = largestDifference (edited.audio, plain.audio, 0, editAt * blockSize);
        const auto plainLevel = plain.audio.getMagnitude (0, at, to - at);
        const auto editedLevel = edited.audio.getMagnitude (0, at, to - at);
        check ("a kick note added while it plays ducks from there on (" + juce::String (toDb (editedLevel), 1) + " against "
                   + juce::String (toDb (plainLevel), 1) + " dBFS just after it), and nothing changed before ("
                   + juce::String (toDb (before), 1) + " dBFS apart)",
               plain.error.isEmpty() && edited.error.isEmpty() && edited.reloads > 0 && before == 0.0f
                   && plainLevel > 1.0e-3f && editedLevel < plainLevel * 0.5f);
        return failures;
    }
}

namespace
{
    // The first of the song's generators of `type`.
    model::Generator generatorOf (const model::Song& song, const char* type)
    {
        for (const auto& g : song.getGenerators())
            if (g.getType() == type)
                return g;
        jassertfalse;
        return song.getGenerators().front();
    }

    // Knobs and switches of the stress song's native instruments turned, as
    // their windows turn them: through the trees.
    void turnKnobs (model::Song& s)
    {
        using G = model::Generator;
        auto tree = [&s] (const char* type)
        {
            const auto g = generatorOf (s, type);
            return g.getInternalState (sync::findInstrumentPluginType (g.getType()));
        };
        const auto slate = plugins::corePluginParameters (sync::findInstrumentPluginType (G::synthType));
        tree (G::synthType).setProperty (slate[(size_t) kernels::slate::Slate::filterFreq].property, 40.0f, nullptr);
        const auto piano = plugins::corePluginParameters (sync::findInstrumentPluginType (G::pianoType));
        tree (G::pianoType).setProperty (piano.front().property, piano.front().start, nullptr);
        tree (G::electricBassType).setProperty ("technique", "slide", nullptr);
        tree (G::acousticDrumsType).setProperty ("compOn", false, nullptr);

        // The patches carve-core builds from: the Kick Designer's (a kick
        // rendered anew while the last one still sounds), the Wavetable's
        // choices and osc A's table, with one of its knobs.
        auto kick = tree (G::gabberKickType);
        auto patch = plugins::GabberKickPlugin::readPatch (kick);
        patch.base = 61.5;
        patch.pitchDecay *= 0.5;
        for (const auto& [id, value] : plugins::GabberKickPlugin::patchProperties (patch))
            kick.setProperty (id, value, nullptr);
        auto wavetable = tree (G::wavetableType);
        wavetable.setProperty (kernels::wt::ids::filterType, 3, nullptr);
        wavetable.setProperty (kernels::wt::ids::oscVoices (0), 5, nullptr);
        kernels::wt::selectFactoryTable (wavetable, 0, 7, nullptr);
        wavetable.setProperty (kernels::wt::getParamDef (kernels::wt::cutoff).id, 900.0f, nullptr);

        // What the generators hold besides their trees: a Sampler sound
        // swapped for another file (its voices stop, the others play on), a
        // drum kit pad's key range moved, and the SF2 players' presets
        // changed on the same font (the notes sounding play on): one to a
        // preset the font lacks (it falls back to the first, where a channel
        // left alone would keep the last), the other from such a preset to
        // one it has.
        auto sampler = generatorOf (s, G::samplerType).getSounds();
        sampler[1].setFile (sampler[3].getFile(), nullptr);
        generatorOf (s, G::drumKitType).getSounds()[2].setKeyRange (36, 36, nullptr);
        for (auto& generator : s.getGenerators())
            if (generator.getType() == juce::StringRef (G::soundFontType))
                generator.setSoundFontPreset (0, generator.getSoundFontProgram() == 40 ? 50 : 12, nullptr);

        // The breaks' loops edited while they play: the first's cuts moved
        // (the slice sounding plays on), the second repitched (a new rate,
        // the slice sounding plays on at it), the third, whose file was
        // missing, pointed at the first's loop.
        std::vector<model::Generator> breaks;
        for (const auto& generator : s.getGenerators())
            if (generator.isBreak())
                breaks.push_back (generator);
        breaks[0].setBreakSlices ({ 0.0, 0.12, 0.33, 0.6, 0.8, 1.1, 1.5 }, 1.7, nullptr);
        breaks[1].setBreakBars (2, nullptr);
        breaks[1].setBreakRepitched (true, nullptr);
        breaks[2].setBreakFile (breaks[0].getBreakFile(), 1.7, 4.0, nullptr);

        // The UTAU singer's lyrics rewritten while it sings (every note sung
        // anew: new snippets, synthesised while the song plays and handed
        // over between two blocks) and its Gain turned.
        auto singer = generatorOf (s, G::utauType);
        const char* const lyrics[] = { "\xe3\x82\x89", "\xe3\x81\x86", "\xe3\x81\x8b" };   // ら う か
        int n = 0;
        for (const auto& pattern : singer.getPatterns())
            for (auto note : pattern.getNotes())
                note.setLyric (juce::String (juce::CharPointer_UTF8 (lyrics[n++ % 3])), nullptr);
        singer.setVoiceStyleValue (model::ids::voiceGain, -4.5, nullptr);

        // The Modelled Voice's lyrics rewritten while it sings (its notes
        // planned anew, the plans swapped in the singer's table between two
        // blocks), its live lyric replaced (the next key starts from its
        // first mora) and a knob of its voice turned.
        const char* const kana[] = { "\xe3\x81\xbe", "\xe3\x81\xb2\xe3\x82\x87", "\xe3\x81\x86" };   // ま ひょ う
        const char* const english[] = { "spring", "+", "child" };
        for (auto voice : { generatorOf (s, G::vocalModelType), generatorOf (s, G::vocalModelEnType) })
        {
            const bool en = voice.isEnglishVocalModel();
            n = 0;
            for (const auto& pattern : voice.getPatterns())
                for (auto note : pattern.getNotes())
                {
                    const auto i = n++ % 3;
                    note.setLyric (juce::String (juce::CharPointer_UTF8 (en ? english[i] : kana[i])), nullptr);
                }
        }
        auto voice = tree (G::vocalModelType);
        voice.setProperty ("liveLyric", juce::String (juce::CharPointer_UTF8 ("\xe3\x81\xa4\xe3\x82\x93\xe3\x81\xa7")), nullptr);   // つんで
        voice.setProperty ("breath", 3.5f, nullptr);
        tree (G::vocalModelEnType).setProperty ("liveLyric", "strength", nullptr);
    }

    // The song's `n`th generator of `type`.
    model::Generator nthOf (const model::Song& song, const char* type, int n)
    {
        for (const auto& g : song.getGenerators())
            if (g.getType() == type && n-- == 0)
                return g;
        jassertfalse;
        return song.getGenerators().front();
    }

    // The instruments carve-core plays itself, while it plays: live notes,
    // a stop and a seek with notes sounding, a loop over a tempo change, and
    // knobs and switches turned (and a sampler's sound, a pad's keys, an
    // SF2 preset, the breaks' loops and the singers' lyrics changed, the
    // UTAU singer's notes synthesised as it plays, the modelled singers'
    // planned anew and their live lyric replaced), all sound as the host's kernels did, to the bit;
    // the knobs are heard from their block on; the windows' meters move; and
    // a drum kit's pads light.
    int checkNativeInstruments (ManualAudioDevices& rig)
    {
        int failures = 0;
        auto check = [&] (const juce::String& what, bool ok)
        {
            std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << what << "\n";
            failures += ok ? 0 : 1;
        };
        std::cout << "The native instruments while they play\n";

        using G = model::Generator;
        const auto song = buildNativeInstrumentsStressSong();
        const int blocks = (int) std::ceil (6.0 * sampleRate / blockSize);
        const int turnAt = 140;
        const auto idOf = [&song] (const char* type) { return generatorOf (song, type).getId(); };
        const auto breakId = [&song] (int n) { return nthOf (song, G::breakType, n).getId(); };
        auto driven = [&] (bool knobs) -> During
        {
            return [&, knobs] (int b, sync::CorePlayback& p, model::Song& s)
            {
                auto key = [&p] (const juce::String& id, int note, int velocity) { p.playLive (id, note, velocity); };
                switch (b)
                {
                    case 2:   key (idOf (G::synthType), 64, 110); key (idOf (G::wavetableType), 60, 100);
                              key (idOf (G::samplerType), 59, 120); key (idOf (G::soundFontType), 64, 100); break;
                    case 136: for (const auto note : { 59, 62, 70 })
                                  key (idOf (G::samplerType), note, 110);
                              key (idOf (G::soundFontType), 67, 110); key (idOf (G::drumKitType), 36, 127); break;
                    case 150: key (idOf (G::drumKitType), 36, 0); key (idOf (G::drumKitType), 36, 100);
                              key (idOf (G::soundFontType), 60, 90); key (idOf (G::samplerType), 64, 100); break;
                    case 200: for (const auto note : { 59, 62, 70 })
                                  key (idOf (G::samplerType), note, 0);
                              key (idOf (G::soundFontType), 67, 0); key (idOf (G::drumKitType), 36, 0);
                              key (idOf (G::soundFontType), 60, 0); key (idOf (G::samplerType), 64, 0); break;
                    case 20:  key (idOf (G::wavetableType), 60, 0); break;
                    case 134: key (idOf (G::gabberKickType), 36, 127);
                              for (const auto note : { 55, 59, 62 })
                                  key (idOf (G::wavetableType), note, 90);
                              break;
                    case 146: key (idOf (G::gabberKickType), 38, 100); break;
                    case 190: for (const auto note : { 55, 59, 62 })
                                  key (idOf (G::wavetableType), note, 0);
                              break;
                    case 12:  key (idOf (G::electricBassType), 45, 90); break;
                    case 30:  key (idOf (G::synthType), 64, 0); key (idOf (G::samplerType), 59, 0);
                              key (idOf (G::soundFontType), 64, 0); break;
                    case 50:  key (idOf (G::electricBassType), 45, 0); break;
                    case 60:  p.stop(); break;
                    case 66:  p.play(); break;
                    case 80:  p.setPositionBeat (sync::TempoMap (s).beatAt (2.1)); break;
                    case 100: p.setLoop (true, sync::TempoMap (s).beatAt (1.6), sync::TempoMap (s).beatAt (2.9)); p.setPositionBeat (sync::TempoMap (s).beatAt (1.6)); break;
                    case 170: key (idOf (G::acousticDrumsType), 38, 127); key (idOf (G::pianoType), 72, 80); break;
                    case 172: key (idOf (G::acousticDrumsType), 38, 0); break;
                    case 220: key (idOf (G::pianoType), 72, 0); break;
                    case 250: p.setLoop (false, 0.0, 0.0); break;
                    default: break;
                }
                // The breaks' slices, played live: held across the edits of
                // their loops (turnKnobs), one with nothing to play until its
                // file is there.
                switch (b)
                {
                    case 3:   key (breakId (0), 39, 120); key (breakId (1), 37, 100); key (idOf (G::utauType), 60, 100); break;
                    case 40:  key (idOf (G::utauType), 60, 0); break;
                    case 138: key (idOf (G::utauType), 64, 110); break;
                    case 160: key (idOf (G::utauType), 64, 0); key (idOf (G::utauType), 55, 90); break;
                    case 230: key (idOf (G::utauType), 55, 0); break;
                    case 28:  key (breakId (0), 39, 0); key (breakId (1), 37, 0); break;
                    case 132: for (int n = 0; n < 3; ++n)
                                  key (breakId (n), 38, 110);
                              break;
                    case 152: key (breakId (0), 38, 0); key (breakId (0), 41, 100); key (breakId (2), 36, 90); break;
                    case 210: for (int n = 0; n < 3; ++n)
                                  key (breakId (n), 38, 0);
                              key (breakId (0), 41, 0); key (breakId (2), 36, 0); break;
                    default:  break;
                }
                // The modelled singers, played live: a key held into the
                // next (they join), one let go and another struck a moment
                // later (it carries on), keys across the stop and the seek,
                // and after the live lyric is replaced (turnKnobs).
                const auto ja = idOf (G::vocalModelType), en = idOf (G::vocalModelEnType);
                switch (b)
                {
                    case 4:   key (ja, 62, 100); break;
                    case 6:   key (en, 57, 90); break;
                    case 24:  key (ja, 64, 100); break;
                    case 34:  key (ja, 62, 0); break;
                    case 36:  key (ja, 64, 0); break;
                    case 44:  key (en, 57, 0); break;
                    case 52:  key (en, 59, 100); break;
                    case 96:  key (en, 59, 0); break;
                    case 142: key (ja, 60, 110); key (en, 52, 80); break;
                    case 176: key (ja, 60, 0); break;
                    case 178: key (ja, 67, 100); break;
                    case 240: key (ja, 67, 0); key (en, 52, 0); break;
                    default:  break;
                }
                if (b == turnAt && knobs)
                    turnKnobs (s);
            };
        };

        auto pass = [&] (bool native, bool knobs)
        {
            plugins::setNativeInstruments (native);
            auto out = play (rig, song, blocks, driven (knobs), true, true, true);
            plugins::setNativeInstruments (true);
            return out;
        };
        const auto native = pass (true, true);
        const auto hosted = pass (false, true);
        const auto untouched = pass (true, false);
        const int length = blocks * blockSize;
        const auto apart = largestDifference (native.audio, hosted.audio, 0, length);
        const auto peak = native.audio.getMagnitude (0, length);
        check ("played natively, they sound as the host's kernels (" + juce::String (toDb (apart), 1) + " dBFS apart; peak "
                   + juce::String (toDb (peak), 1) + " dBFS, " + juce::String (native.reloads) + " reloads)",
               native.error.isEmpty() && hosted.error.isEmpty() && apart == 0.0f && peak > 1.0e-3f);
        const auto before = largestDifference (native.audio, untouched.audio, 0, turnAt * blockSize);
        const auto after = largestDifference (native.audio, untouched.audio, turnAt * blockSize, length);
        check ("knobs and switches turned while they play are heard from there on (" + juce::String (toDb (after), 1)
                   + " dBFS apart after, " + juce::String (toDb (before), 1) + " before)",
               untouched.error.isEmpty() && before == 0.0f && after > 1.0e-3f);

        // The windows' meters, through the meter ring: the piano's keys, the
        // drums' hits. (Made only now: a window's Shared kept for the
        // Electric Bass or the drums would leave the host's kernels reading
        // their switches from it rather than the tree.)
        {
            using plugins::LiveShared;
            const auto piano = LiveShared::obtain<plugins::PianoKernel> (LiveShared::instrumentKey (idOf (G::pianoType)));
            const auto drums = LiveShared::obtain<plugins::DrumSynthKernel> (LiveShared::instrumentKey (idOf (G::drumSynthType)));
            const auto acoustic = LiveShared::obtain<plugins::AcousticDrumsKernel> (LiveShared::instrumentKey (idOf (G::acousticDrumsType)));
            const auto wavetable = LiveShared::obtain<kernels::wt::WavetableKernel> (LiveShared::instrumentKey (idOf (G::wavetableType)));
            const auto slicer = LiveShared::obtain<kernels::breakslicer::BreakSlicer> (LiveShared::instrumentKey (breakId (0)));
            const auto singing = LiveShared::find<plugins::VocalModelKernel> (LiveShared::instrumentKey (idOf (G::vocalModelType)));
            float sungHz = 0.0f;
            int mostVoices = 0, mostWavetableVoices = 0, sliceSeen = -1;
            double breakSeconds = 0.0;
            float positionSeen = -1.0f;
            const auto metered = play (rig, song, 120, [&] (int b, sync::CorePlayback&, model::Song&)
            {
                if (b % 10 == 0)
                {
                    pump (40);
                    mostVoices = std::max (mostVoices, piano->voiceCount.load());
                    mostWavetableVoices = std::max (mostWavetableVoices, wavetable->voiceCount.load());
                    positionSeen = std::max (positionSeen, wavetable->livePosition[0].load());
                    sliceSeen = std::max (sliceSeen, slicer->playingSlice.load());
                    breakSeconds = std::max (breakSeconds, slicer->playingSeconds.load());
                    if (singing != nullptr && singing->voiced.load())
                        sungHz = std::max (sungHz, singing->sungHz.load());
                }
            });
            pump (40);
            std::uint32_t drumHits = 0, acousticHits = 0;
            for (const auto& h : drums->hitCounts)
                drumHits += h.load();
            for (const auto& h : acoustic->hitCounts)
                acousticHits += h.load();
            check ("their windows' meters move (the piano's keys, at most " + juce::String (mostVoices) + " sounding; "
                       + juce::String ((int) drumHits) + " drum synth hits, " + juce::String ((int) acousticHits)
                       + " acoustic drum hits; the wavetable's voices, at most " + juce::String (mostWavetableVoices)
                       + ", reading osc A at " + juce::String (positionSeen, 2) + "; the break's playhead up to slice "
                       + juce::String (sliceSeen) + ", " + juce::String (breakSeconds, 2) + " s in; the modelled singer at up to "
                       + juce::String (sungHz, 1) + " Hz)",
                   metered.error.isEmpty() && mostVoices > 0 && drumHits > 0 && acousticHits > 0 && mostWavetableVoices > 0
                       && positionSeen >= 0.0f && sliceSeen >= 0 && breakSeconds > 0.0 && sungHz > 0.0f);
        }

        // A drum kit's pads light while it plays, native or hosted: the notes
        // it is handed are counted for the window (NoteMonitorKernel's Shared,
        // which carve-core writes for a native one).
        for (const bool played : { true, false })
        {
            plugins::setNativeInstruments (played);
            auto kitSong = model::Song::create ("pads");
            auto kit = kitSong.addGenerator ("Kit", G::drumKitType, nullptr);
            auto pattern = kit.addPattern ("Beat", 4.0, nullptr);
            for (const auto beat : { 0.0, 1.0, 2.0, 3.0 })
                pattern.addNote (beat, 0.25, 36, 110, nullptr);
            pattern.addNote (1.0, 0.25, 38, 90, nullptr);
            kitSong.getPlaylist().addClip (kit, pattern, 0.0, nullptr);
            const auto monitor = plugins::LiveShared::obtain<plugins::NoteMonitorKernel> (plugins::LiveShared::monitorKey (kit.getId()));
            const auto kicksBefore = monitor->hitCounts[36].load(), snaresBefore = monitor->hitCounts[38].load();
            const auto padded = play (rig, kitSong, (int) (2.2 * sampleRate / blockSize), {});
            plugins::setNativeInstruments (true);
            const auto kicks = monitor->hitCounts[36].load() - kicksBefore, snares = monitor->hitCounts[38].load() - snaresBefore;
            const auto held = std::any_of (monitor->held.begin(), monitor->held.end(), [] (const auto& h) { return h.load(); });
            check (juce::String (played ? "natively, " : "hosted, ") + "a drum kit's pads light while it plays ("
                       + juce::String ((int) kicks) + " kicks, " + juce::String ((int) snares) + " snares counted; "
                       + (held ? "a key still held" : "none held") + " at the end)",
                   padded.error.isEmpty() && kicks == 4 && snares == 1 && ! held);
        }
        return failures;
    }
}

namespace
{
    // An Apple Audio Unit, on every Mac: an external plugin the checks can
    // count on. `identifier` as JUCE writes one ("Synths/aumu,dls ,appl").
    std::optional<juce::PluginDescription> appleUnit ([[maybe_unused]] const juce::String& identifier)
    {
       #if JUCE_MAC && CARVE_PLUGIN_HOSTING
        plugins::PluginHost::Ptr host;
        for (auto* format : host->formats.getFormats())
        {
            juce::OwnedArray<juce::PluginDescription> found;
            if (format->getName() == "AudioUnit")
                format->findAllTypesForFile (found, "AudioUnit:" + identifier);
            if (! found.isEmpty())
                return *found[0];
        }
       #endif
        return std::nullopt;
    }

    // Reset Sound (CorePlayback::resetSound, then the song loaded, as
    // MainComponent::resetSound does): keys struck and never let go, into
    // each instrument through a delay and a reverb, must be silent at once
    // and play as ever after; and playing must play on to the next note.
    int checkResetSound (ManualAudioDevices& rig)
    {
        int failures = 0;
        std::cout << "The sound reset with notes stuck\n";

        using G = model::Generator;
        auto all = buildNativeInstrumentsStressSong (false);
        const auto synth = appleUnit ("Synths/aumu,dls ,appl");
        const auto reverb = appleUnit ("Effects/aufx,mrev,appl");
        auto addHosted = [&] (const char* name, const char* type, bool withReverb)
        {
            auto generator = all.addGenerator (name, type, nullptr);
            if (juce::String (type) == G::pluginType)
                generator.setPlugin (*synth, nullptr);
            if (withReverb)
                generator.getEffectChain().addEffect (model::Effect::externalType, nullptr, nullptr).setPlugin (*reverb, nullptr);
            auto pattern = generator.addPattern ("P", 3.0, nullptr);
            for (const auto beat : { 0.0, 1.0, 2.5 })
                pattern.addNote (beat, 0.5, 60, 110, nullptr);
            all.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
        };
        if (synth)
            addHosted ("Apple's DLSMusicDevice", G::pluginType, false);
        if (reverb)
            addHosted ("Slate through Apple's AUMatrixReverb", G::synthType, true);

        double slowest = 0.0;
        const auto reset = [&slowest] (sync::CorePlayback& p, model::Song& s)
        {
            const auto started = juce::Time::getMillisecondCounterHiRes();
            juce::String e;
            p.resetSound();
            p.load (s, e);
            jassert (e.isEmpty());
            slowest = std::max (slowest, juce::Time::getMillisecondCounterHiRes() - started);
        };

        for (size_t g = 0; g < all.getGenerators().size(); ++g)
        {
            model::Song song (all.state.createCopy());
            auto generators = song.getGenerators();
            auto generator = generators[g];
            // A break of a file that is not there plays nothing to reset.
            if (generator.isBreak() && ! generator.getBreakFile().existsAsFile())
                continue;
            for (size_t other = 0; other < generators.size(); ++other)
                generators[other].setMuted (other != g, nullptr);
            // The song's own effects out: filters automated nearly shut.
            const bool apple = generator.getName().contains ("Apple");
            if (auto chain = generator.getEffectChain(); ! apple)
            {
                for (const auto& effect : chain.getEffects())
                    chain.removeEffect (effect, nullptr);
                for (const auto* effect : { "delay", "reverb" })
                    chain.addEffect (effect, nullptr, nullptr);
            }

            const auto id = generator.getId();
            std::vector<int> keys;
            for (const auto& note : generator.getPatterns()[0].getNotes())
                if (note.getStart() < 0.5)
                    keys.push_back (note.getPitch());
            // The next note after the reset, on a key known to sound (not
            // every pad of a kit does).
            for (auto note : generator.getPatterns()[0].getNotes())
                if (note.getStart() > 2.4)
                    note.setPitch (keys.front(), nullptr);
            auto strike = [&] (sync::CorePlayback& p)
            {
                for (const auto key : keys)
                    p.playLive (id, key, 110);
            };

            const auto report = [&] (const juce::String& what, bool ok)
            {
                std::cout << "  " << (ok ? "ok    " : "FAILED") << " " << generator.getName() << ": " << what << "\n";
                failures += ok ? 0 : 1;
            };
            const auto level = [] (const Pass& pass, int from, int to)
            {
                return pass.audio.getMagnitude (from * blockSize, (to - from) * blockSize);
            };
            const auto db = [] (float x) { return juce::String (toDb (x), 1); };

            // Stopped. Four blocks (43 ms) are left for what was cut off to
            // fall away.
            constexpr int struckAt = 4, resetAt = 24, quietAt = resetAt + 4, againAt = 70, blocks = 90;
            auto stuck = [&] (bool resets)
            {
                return play (rig, song, blocks, [&, resets] (int b, sync::CorePlayback& p, model::Song& s)
                {
                    if (b == struckAt || (b == againAt && resets))
                        strike (p);
                    if (b == resetAt && resets)
                        reset (p, s);
                }, false, false, true);
            };
            const auto left = stuck (false);
            const auto cut = stuck (true);
            const auto before = level (cut, struckAt, resetAt), leftOn = level (left, quietAt, againAt);
            const auto quiet = level (cut, quietAt, againAt), again = level (cut, againAt, againAt + resetAt - struckAt);
            report ("silent once reset (" + db (before) + " dBFS before, " + db (quiet) + " after; left alone, " + db (leftOn) + ")",
                    left.error.isEmpty() && cut.error.isEmpty() && before > 1.0e-3f && leftOn > 1.0e-4f && quiet < 1.0e-5f);
            report ("the same keys play again (" + db (again) + " dBFS)", again > before * 0.5f && (apple || again < before * 2.0f));   // DLSMusicDevice starts quiet

            // The cut itself: no bigger a step than the sound made of its own.
            float step = 0.0f, ownStep = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = struckAt * blockSize; i <= resetAt * blockSize; ++i)
                {
                    const auto size = std::abs (cut.audio.getSample (ch, i) - cut.audio.getSample (ch, i - 1));
                    auto& most = i == resetAt * blockSize ? step : ownStep;
                    most = std::max (most, size);
                }
            report ("no click where it is cut (a step of " + db (step) + " dBFS; its own, up to " + db (ownStep) + ")",
                    step <= ownStep);

            // Playing, between the notes on beats 1 and 2.5, keys stuck too.
            const sync::TempoMap tempo (song);
            const auto blockOf = [&] (double beats) { return (int) (tempo.secondsAt (beats) * sampleRate / blockSize); };
            double endedAt = 0.0, plainEndedAt = 0.0;
            bool stillPlaying = false;
            auto rolling = [&] (bool resets, double& ended)
            {
                return play (rig, song, blockOf (3.0), [&, resets] (int b, sync::CorePlayback& p, model::Song& s)
                {
                    if (b == blockOf (1.0) && resets)
                        strike (p);
                    if (b == blockOf (1.7) && resets)
                        reset (p, s);
                    ended = p.getPosition();
                    stillPlaying = p.isPlaying();
                }, true, false, true);
            };
            const auto plain = rolling (false, plainEndedAt);
            const auto played = rolling (true, endedAt);
            const auto between = level (played, blockOf (1.7) + 4, blockOf (1.95));
            const auto next = level (played, blockOf (2.5), blockOf (2.95)), plainNext = level (plain, blockOf (2.5), blockOf (2.95));
            report ("playing, silent until the next note (" + db (between) + " dBFS), which sounds (" + db (next) + "; never reset, "
                        + db (plainNext) + "), and the playhead goes on",
                    played.error.isEmpty() && between < 1.0e-5f && next > 1.0e-3f && next > plainNext * 0.5f && stillPlaying
                        && juce::exactlyEqual (endedAt, plainEndedAt));
        }

        // A whole song's worth.
        for (int i = 0; i < model::sampleSongNames().size(); ++i)
            play (rig, model::buildSampleSong (i), 60, [&] (int b, sync::CorePlayback& p, model::Song& s) { if (b == 40) reset (p, s); });
        std::cout << "  the slowest reset, the sample songs' included, took " << juce::String (slowest, 1) << " ms\n";
        return failures;
    }
}

int runResetSoundCheck()
{
    ManualAudioDevices rig (sampleRate, blockSize);
    const int failures = checkResetSound (rig);
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}

int runNativeInstrumentsPlaybackCheck()
{
    ManualAudioDevices rig (sampleRate, blockSize);
    const int failures = checkNativeInstruments (rig);
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}

int runCorePlaybackCheck (const juce::File& songFile)
{
    ManualAudioDevices rig (sampleRate, blockSize);

    int failures = 0;
    if (songFile != juce::File())
    {
        auto song = model::Song::loadFromFile (songFile);
        if (! song)
        {
            std::cerr << "Could not parse project file: " << songFile.getFullPathName() << "\n";
            return 1;
        }
        failures += checkSong (rig, *song, songFile.getFileName());
    }
    else
    {
        keyedScenarios = true;
        const auto names = model::sampleSongNames();
        for (int i = 0; i < names.size(); ++i)
            failures += checkSong (rig, model::buildSampleSong (i), names[i]);
        references::save();
        failures += checkDucker (rig);
        failures += checkNativeInstruments (rig);
        failures += checkResetSound (rig);
    }
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}
int runNoteOffPlaybackChecks()
{
    ManualAudioDevices rig (sampleRate, blockSize);
    const int failures = checkNoteOffs (rig) + checkSingersStopped (rig);
    std::cout << (failures == 0 ? "all passed" : juce::String (failures) + " failed") << "\n";
    return failures;
}

} // namespace carve::test
