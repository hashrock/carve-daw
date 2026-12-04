#include "VoiceSynth.h"

#include "SungPitch.h"

#include <algorithm>
#include <list>
#include <mutex>

#include <juce_audio_formats/juce_audio_formats.h>

#include <world/cheaptrick.h>
#include <world/d4c.h>
#include <world/harvest.h>
#include <world/synthesis.h>

namespace carve::voice
{

namespace
{
    constexpr double framePeriodMs = 5.0;

    // A sung note's range, a little wider than any voice: WORLD's defaults
    // (71..800 Hz) clip a high soprano's head voice.
    constexpr double f0FloorHz = 70.0;
    constexpr double f0CeilHz = 1100.0;

    // A reader for a WAV file, or nothing. The stream is checked first:
    // WavAudioFormat reads from whatever it is given, and a file that cannot
    // be opened -- an oto.ini naming a recording that is not there, or one
    // whose name is spelled in another Unicode normalisation than the file
    // system's -- crashed the synthesis worker.
    std::unique_ptr<juce::AudioFormatReader> openWav (const juce::File& file)
    {
        auto stream = file.createInputStream();

        if (stream == nullptr)
            return {};

        juce::WavAudioFormat wav;
        return std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (stream.release(), true));
    }

    // Reads a stretch of a WAV file as mono doubles: [startMs, endMs), with
    // endMs <= 0 meaning the end of the file. Empty on failure.
    std::vector<double> readRegion (const juce::File& file, double startMs, double endMs, int& sampleRate,
                                    double& fileLengthMs, juce::String& error)
    {
        auto reader = openWav (file);

        if (reader == nullptr)
        {
            error = "Cannot read " + file.getFileName();
            return {};
        }

        sampleRate = (int) reader->sampleRate;
        fileLengthMs = 1000.0 * (double) reader->lengthInSamples / reader->sampleRate;

        const auto start = juce::jlimit ((juce::int64) 0, reader->lengthInSamples,
                                         (juce::int64) std::llround (startMs * 0.001 * reader->sampleRate));
        const auto end = endMs <= 0.0 ? reader->lengthInSamples
                                      : juce::jlimit (start, reader->lengthInSamples,
                                                      (juce::int64) std::llround (endMs * 0.001 * reader->sampleRate));
        const auto length = (int) (end - start);

        if (length <= 0)
        {
            error = "Empty region in " + file.getFileName();
            return {};
        }

        juce::AudioBuffer<float> buffer ((int) reader->numChannels, length);
        reader->read (&buffer, 0, length, start, true, true);

        std::vector<double> mono ((size_t) length, 0.0);
        const auto scale = 1.0 / juce::jmax (1, buffer.getNumChannels());

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            const auto* data = buffer.getReadPointer (ch);

            for (int i = 0; i < length; ++i)
                mono[(size_t) i] += data[i] * scale;
        }

        return mono;
    }

    // Where an entry's sound ends, in ms from the start of the file.
    double cutoffEndMs (const OtoEntry& entry, double fileLengthMs)
    {
        const auto end = entry.cutoffMs < 0.0 ? entry.offsetMs - entry.cutoffMs : fileLengthMs - entry.cutoffMs;
        return entry.endLimitMs > 0.0 ? juce::jmin (end, entry.endLimitMs) : end;
    }

    double fileLengthMsOf (const juce::File& file)
    {
        auto reader = openWav (file);
        return reader != nullptr ? 1000.0 * (double) reader->lengthInSamples / reader->sampleRate : 0.0;
    }

    //==========================================================================
    // WORLD analysis of one stretch of a recording: the pitch, the spectral
    // envelope and the aperiodicity, every 5 ms.
    //
    // The envelope and the aperiodicity -- all but a sliver of it -- are
    // kept as floats, a frame to a row of one block each: half the memory of
    // WORLD's doubles, and what float leaves out is far below hearing (the
    // synthesised notes differ from the all-double ones by about -150 dB of
    // the signal, no sample off by more than -127 dBFS on three real banks).
    // The pitch stays double.
    struct Analysis
    {
        int fs = 44100;
        int fftSize = 2048;
        int bins = 1025;
        std::vector<double> f0;
        std::vector<float> spectrum, aperiodicity;   // frame by frame, bins to a frame

        int getNumFrames() const  { return (int) f0.size(); }
        const float* spectrumRow (int frame) const       { return spectrum.data() + (size_t) frame * (size_t) bins; }
        const float* aperiodicityRow (int frame) const   { return aperiodicity.data() + (size_t) frame * (size_t) bins; }

        size_t getBytes() const
        {
            return sizeof (Analysis) + f0.capacity() * sizeof (double)
                   + (spectrum.capacity() + aperiodicity.capacity()) * sizeof (float);
        }
    };

    // The pitch, frame by frame, 0 where the recording is unvoiced. Harvest,
    // not DIO: on a short stretch that is all consonant -- "ng k", "l l", "t w"
    // of an English bank -- DIO calls the voiced ng, l and w unvoiced, and
    // they were sung as a breath of noise with a pop where the voice cut in.
    std::vector<double> estimateF0 (const std::vector<double>& x, int fs, std::vector<double>& times)
    {
        HarvestOption option;
        InitializeHarvestOption (&option);
        option.frame_period = framePeriodMs;
        option.f0_floor = f0FloorHz;
        option.f0_ceil = f0CeilHz;

        const auto frames = GetSamplesForHarvest (fs, (int) x.size(), framePeriodMs);
        times.assign ((size_t) frames, 0.0);
        std::vector<double> f0 ((size_t) frames, 0.0);

        Harvest (x.data(), (int) x.size(), fs, &option, times.data(), f0.data());
        return f0;
    }

    std::shared_ptr<const Analysis> analyse (const std::vector<double>& x, int fs)
    {
        auto analysis = std::make_shared<Analysis>();
        analysis->fs = fs;

        std::vector<double> times;
        analysis->f0 = estimateF0 (x, fs, times);
        const auto frames = analysis->getNumFrames();

        CheapTrickOption cheapTrick;
        InitializeCheapTrickOption (fs, &cheapTrick);
        cheapTrick.f0_floor = f0FloorHz;
        cheapTrick.fft_size = GetFFTSizeForCheapTrick (fs, &cheapTrick);
        analysis->fftSize = cheapTrick.fft_size;

        analysis->bins = analysis->fftSize / 2 + 1;
        const auto bins = (size_t) analysis->bins;

        // WORLD works in doubles: one matrix of them, filled by each step in
        // turn and kept as floats.
        std::vector<double> work ((size_t) frames * bins, 0.0);
        std::vector<double*> rows;

        for (int i = 0; i < frames; ++i)
            rows.push_back (work.data() + (size_t) i * bins);

        auto keep = [&work] (std::vector<float>& into)
        {
            into.resize (work.size());
            std::transform (work.begin(), work.end(), into.begin(), [] (double v) { return (float) v; });
        };

        CheapTrick (x.data(), (int) x.size(), fs, times.data(), analysis->f0.data(), frames,
                    &cheapTrick, rows.data());
        keep (analysis->spectrum);

        std::fill (work.begin(), work.end(), 0.0);
        D4COption d4c;
        InitializeD4COption (&d4c);
        D4C (x.data(), (int) x.size(), fs, times.data(), analysis->f0.data(), frames,
             analysis->fftSize, &d4c, rows.data());
        keep (analysis->aperiodicity);

        return analysis;
    }

    // The analyses of the stretches sung most recently. A phrase repeats its
    // syllables, and a pattern is re-sung whole whenever one note of it
    // changes, so most of a re-render is syllables analysed a moment ago.
    //
    // Bounded by bytes rather than by count: an analysis grows with its
    // stretch, and a connected (VCV) bank's are several times a single-sound
    // bank's. Which analyses are kept never changes what is sung -- WORLD's
    // analysis is deterministic -- only how soon an edit is heard. About 1.6
    // MB a second of recording, so the desktop's holds some 50 seconds of
    // stretches, a phone's half that.
   #if JUCE_IOS
    constexpr size_t defaultAnalysisCacheBytes = (size_t) 40 << 20;
   #else
    constexpr size_t defaultAnalysisCacheBytes = (size_t) 80 << 20;
   #endif

    struct RecentAnalysis
    {
        juce::String key;
        std::shared_ptr<const Analysis> analysis;
        size_t bytes = 0;
    };

    std::mutex recentMutex;
    std::list<RecentAnalysis> recentAnalyses;
    size_t recentBytes = 0;
    size_t recentBudget = defaultAnalysisCacheBytes;
    size_t recentHits = 0, recentMisses = 0;

    // With the lock held. The newest is kept even when it is over the budget
    // on its own: the note being sung needs it.
    void trimRecent()
    {
        while (recentAnalyses.size() > 1 && recentBytes > recentBudget)
        {
            recentBytes -= recentAnalyses.back().bytes;
            recentAnalyses.pop_back();
        }
    }

    std::shared_ptr<const Analysis> analyseCached (const juce::File& file, double startMs, double endMs,
                                                  const std::vector<double>& x, int fs)
    {
        const auto key = file.getFullPathName() + "|" + juce::String (file.getLastModificationTime().toMilliseconds())
                         + "|" + juce::String (startMs, 3) + "|" + juce::String (endMs, 3);

        {
            const std::lock_guard<std::mutex> lock (recentMutex);

            for (auto it = recentAnalyses.begin(); it != recentAnalyses.end(); ++it)
                if (it->key == key)
                {
                    recentAnalyses.splice (recentAnalyses.begin(), recentAnalyses, it);
                    ++recentHits;
                    return it->analysis;
                }

            ++recentMisses;
        }

        auto analysis = analyse (x, fs);
        const auto bytes = analysis->getBytes();

        const std::lock_guard<std::mutex> lock (recentMutex);
        recentAnalyses.push_front ({ key, analysis, bytes });
        recentBytes += bytes;
        trimRecent();

        return analysis;
    }

    // Row `frame` of an analysis's spectrum or aperiodicity, between frames
    // read linearly, back in doubles for WORLD.
    template <typename RowAt>
    void interpolateRow (const Analysis& analysis, RowAt rowAt, double frame, std::vector<double>& out)
    {
        const auto last = analysis.getNumFrames() - 1;
        const auto i0 = juce::jlimit (0, last, (int) std::floor (frame));
        const auto i1 = juce::jmin (last, i0 + 1);
        const auto a = juce::jlimit (0.0, 1.0, frame - (double) i0);

        const auto* r0 = (analysis.*rowAt) (i0);
        const auto* r1 = (analysis.*rowAt) (i1);
        const auto bins = (size_t) analysis.bins;
        out.resize (bins);

        for (size_t b = 0; b < bins; ++b)
            out[b] = (double) r0[b] * (1.0 - a) + (double) r1[b] * a;
    }
}

AnalysisCacheStats getAnalysisCacheStats()
{
    const std::lock_guard<std::mutex> lock (recentMutex);
    AnalysisCacheStats stats;
    stats.budget = recentBudget;
    stats.hits = recentHits;
    stats.misses = recentMisses;

    for (const auto& recent : recentAnalyses)
    {
        ++stats.entries;
        stats.frames += (size_t) recent.analysis->getNumFrames();
        stats.bytes += recent.bytes;
    }

    return stats;
}

void setAnalysisCacheBudget (size_t bytes)
{
    const std::lock_guard<std::mutex> lock (recentMutex);
    recentBudget = bytes > 0 ? bytes : defaultAnalysisCacheBytes;
    trimRecent();
}

void clearAnalysisCache()
{
    const std::lock_guard<std::mutex> lock (recentMutex);
    recentAnalyses.clear();
    recentBytes = 0;
    recentHits = recentMisses = 0;
}

std::optional<RenderedNote> renderNote (const NoteRender& request, juce::String& error)
{
    const auto& entry = request.entry;
    const auto fileLengthMs = fileLengthMsOf (entry.file);

    if (fileLengthMs <= 0.0)
    {
        error = "Cannot read " + entry.file.getFileName();
        return std::nullopt;
    }

    // A shortened preutterance enters the recording later by the same amount,
    // and takes that much off the fixed (consonant) part, so the note still
    // lands on the same point of the recording.
    const auto stretch = juce::jlimit (0.25, 4.0, request.consonantStretch);
    const auto shift = juce::jmax (0.0, entry.preutterMs - request.preutterMs / stretch);
    const auto startMs = entry.offsetMs + shift;
    const auto endMs = juce::jmax (startMs + 2.0 * framePeriodMs, cutoffEndMs (entry, fileLengthMs));
    const auto consonantMs = juce::jmax (0.0, entry.consonantMs - shift);   // in the recording
    const auto consonantOutMs = consonantMs * stretch;                      // as sung

    int fs = 44100;
    double unusedLength = 0.0;
    const auto x = readRegion (entry.file, startMs, endMs, fs, unusedLength, error);

    if (x.size() < (size_t) (fs * 3 * framePeriodMs / 1000.0))
    {
        if (error.isEmpty())
            error = "Region too short in " + entry.file.getFileName();

        return std::nullopt;
    }

    const auto analysis = analyseCached (entry.file, startMs, endMs, x, fs);
    const auto sourceMs = 1000.0 * (double) x.size() / fs;
    const auto sourceFrames = analysis->getNumFrames();

    // Output time to source time: the fixed part plays as recorded, and the
    // rest is stretched to fill the note when the note is longer than the
    // recording -- never squeezed, so a short note sings the start of the
    // vowel at its natural speed rather than a sped-up whole one.
    const auto vowelSourceMs = juce::jmax (framePeriodMs, sourceMs - consonantMs);

    auto sourceTimeFor = [&] (double outMs)
    {
        if (outMs <= consonantOutMs)
            return outMs / stretch;

        const auto vowelOutMs = juce::jmax (framePeriodMs, request.lengthMs - consonantOutMs);
        const auto into = outMs - consonantOutMs;

        if (vowelOutMs <= vowelSourceMs)
            return consonantMs + into;

        return consonantMs + into * vowelSourceMs / vowelOutMs;
    };

    // The pitch the note is sung at: its own, and when it follows straight on
    // from another, a glide from that one across the note's start, and the
    // vibrato -- voice::sung, which the piano roll draws the same line by --
    // and whatever pitch was drawn on top of that.
    const auto noteStartMs = request.preutterMs - request.anchorMs;

    sung::Shape shape;
    shape.midi = sung::midiForHz (request.targetHz);

    if (request.fromHz && *request.fromHz > 0.0)
        shape.fromMidi = sung::midiForHz (*request.fromHz);

    shape.glideMs = request.portamentoMs;
    shape.vibrato = request.vibrato;
    shape.vibratoHz = request.vibratoRate;
    shape.overshoot = request.overshoot;
    shape.scoop = request.scoop;
    shape.lengthMs = request.noteLengthMs;
    shape.beforeMidi = request.beforeMidi;
    shape.afterMidi = request.afterMidi;

    auto drawnCentsAt = [&] (double outMs)
    {
        const auto& cents = request.pitchCents;

        if (cents.empty() || outMs < 0.0)
            return 0.0;

        const auto position = outMs / NoteRender::pitchStepMs;
        const auto i0 = (size_t) position;

        if (i0 + 1 >= cents.size())
            return i0 < cents.size() ? (double) cents[i0] : 0.0;

        const auto a = position - (double) i0;
        return cents[i0] * (1.0 - a) + cents[i0 + 1] * a;
    };

    // From where the next note's glide begins, its line: the line the roll
    // draws hands over to the next note there too (model::singing).
    sung::Shape next;

    if (request.nextHz)
    {
        next.midi = sung::midiForHz (*request.nextHz);
        next.fromMidi = shape.midi;
        next.glideMs = request.nextGlideMs;
        next.overshoot = request.overshoot;
        next.beforeMidi = shape.midi;
        shape.handoverMs = request.nextStartMs - sung::leadMsOf (next);
    }

    auto targetHzAt = [&] (double outMs)
    {
        const auto ms = outMs - noteStartMs;
        const auto line = request.nextHz && ms >= request.nextStartMs - sung::leadMsOf (next)
                            ? sung::pitchAt (next, ms - request.nextStartMs)
                            : sung::pitchAt (shape, ms);
        return hzForMidiNote (line + drawnCentsAt (outMs) / 100.0);
    };

    const auto outFrames = juce::jmax (2, (int) std::ceil (request.lengthMs / framePeriodMs) + 1);
    const auto bins = (size_t) analysis->fftSize / 2 + 1;

    // The voice's colouring, each a no-op at its default.
    //
    // Gender warps the frequency axis of the envelope: reading it from a
    // higher frequency than the one being written moves every formant down,
    // which is what a longer vocal tract does. +-100 is about a fifth.
    const auto formantRatio = std::pow (2.0, request.gender / 100.0 * 0.6);

    // Breath scales the aperiodicity -- the share of each band that is noise
    // rather than voice -- from a quarter to four times as recorded.
    const auto breathFactor = std::pow (2.0, (request.breath - 50.0) / 25.0);

    // Brightness tilts the envelope about 1 kHz, up to 6 dB an octave.
    const auto tiltDbPerOctave = request.brightness / 100.0 * 6.0;

    // Modulation keeps that share of the recording's own pitch movement
    // around its median, on top of the note's pitch.
    const auto modulation = juce::jlimit (0.0, 1.0, request.modulation / 100.0);
    double sourceMedianHz = 0.0;

    if (modulation > 0.0)
    {
        std::vector<double> voiced;

        for (auto hz : analysis->f0)
            if (hz > 0.0)
                voiced.push_back (hz);

        if (! voiced.empty())
        {
            std::nth_element (voiced.begin(), voiced.begin() + (long) voiced.size() / 2, voiced.end());
            sourceMedianHz = voiced[voiced.size() / 2];
        }
    }

    const bool warps = std::abs (formantRatio - 1.0) > 1.0e-9;
    const bool tilts = std::abs (tiltDbPerOctave) > 1.0e-9;
    const bool breathes = std::abs (breathFactor - 1.0) > 1.0e-9;
    std::vector<double> tilt;

    if (tilts)
    {
        tilt.resize (bins, 1.0);

        for (size_t b = 1; b < bins; ++b)
        {
            const auto hz = juce::jmax (100.0, (double) b * fs / analysis->fftSize);
            tilt[b] = std::pow (10.0, tiltDbPerOctave * std::log2 (hz / 1000.0) / 10.0);   // a power spectrum
        }

        tilt[0] = tilt[1];
    }

    // The envelope read at `ratio` times each bin's frequency, linearly.
    auto warp = [bins, formantRatio] (std::vector<double>& row, bool isAperiodicity)
    {
        const auto source = row;

        for (size_t b = 0; b < bins; ++b)
        {
            const auto at = (double) b * formantRatio;
            const auto i0 = (size_t) at;

            if (i0 + 1 >= bins)
                row[b] = isAperiodicity ? source[bins - 1] : source[bins - 1] * 1.0e-3;   // above the top: almost nothing
            else
                row[b] = source[i0] + (source[i0 + 1] - source[i0]) * (at - (double) i0);
        }
    };

    std::vector<double> f0 ((size_t) outFrames, 0.0);
    std::vector<std::vector<double>> spectrum ((size_t) outFrames), aperiodicity ((size_t) outFrames);

    for (int k = 0; k < outFrames; ++k)
    {
        const auto outMs = k * framePeriodMs;
        const auto sourceFrame = juce::jlimit (0.0, (double) (sourceFrames - 1), sourceTimeFor (outMs) / framePeriodMs);

        auto& sp = spectrum[(size_t) k];
        auto& ap = aperiodicity[(size_t) k];
        interpolateRow (*analysis, &Analysis::spectrumRow, sourceFrame, sp);
        interpolateRow (*analysis, &Analysis::aperiodicityRow, sourceFrame, ap);

        if (warps)
        {
            warp (sp, false);
            warp (ap, true);
        }

        if (tilts)
            for (size_t b = 0; b < bins; ++b)
                sp[b] *= tilt[b];

        if (breathes)
            for (size_t b = 0; b < bins; ++b)
                ap[b] = juce::jlimit (0.001, 0.999999, ap[b] * breathFactor);

        // Voicing follows the recording: a consonant stays unvoiced, and
        // only what was sung with pitch is given the note's.
        const auto nearest = juce::jlimit (0, sourceFrames - 1, (int) std::lround (sourceFrame));
        const auto sourceHz = analysis->f0[(size_t) nearest];
        auto hz = sourceHz > 0.0 ? targetHzAt (outMs) : 0.0;

        if (hz > 0.0 && sourceMedianHz > 0.0)
            hz *= std::pow (sourceHz / sourceMedianHz, modulation);

        if (hz > 0.0 && request.snap > 0.0)
            hz = hzForMidiNote (sung::snapped (sung::midiForHz (hz), request.snap));

        f0[(size_t) k] = hz;
    }

    std::vector<const double*> spectrumRows, aperiodicityRows;

    for (int k = 0; k < outFrames; ++k)
    {
        jassert (spectrum[(size_t) k].size() == bins);
        spectrumRows.push_back (spectrum[(size_t) k].data());
        aperiodicityRows.push_back (aperiodicity[(size_t) k].data());
    }

    const auto outSamples = juce::jmax (1, (int) std::floor ((outFrames - 1) * framePeriodMs * 0.001 * fs) + 1);
    std::vector<double> y ((size_t) outSamples, 0.0);

    Synthesis (f0.data(), outFrames, spectrumRows.data(), aperiodicityRows.data(),
               analysis->fftSize, framePeriodMs, fs, outSamples, y.data());

    RenderedNote rendered;
    rendered.sampleRate = fs;

    const auto wanted = juce::jmax (1, (int) std::llround (request.lengthMs * 0.001 * fs));
    rendered.audio.setSize (1, wanted);
    rendered.audio.clear();

    auto* out = rendered.audio.getWritePointer (0);
    const auto copied = juce::jmin (wanted, outSamples);

    // Its level evened out: a recording made a little quiet or loud is
    // moved most of the way to the rest. A step that is nearly all consonant
    // ("ng k") has little to bring up, and is brought up no further than a
    // limit, so it is not made a vowel's equal.
    auto headGain = (double) request.gain, ownGain = (double) request.gain;
    int rampFrom = 0, rampTo = 0;   // where the one gives way to the other

    if (request.normalize > 0.0)
    {
        // How loud it is: the level of its loudest 50 ms, which is how loud
        // it sounds -- a peak is a click or a plosive as often as a vowel.
        const auto length = juce::jmin (outSamples, wanted);
        const auto window = juce::jmax (1, juce::jmin (length, (int) std::llround (0.05 * fs)));

        auto loudestFrom = [&] (int from)
        {
            double sum = 0.0, loudest = 0.0;

            for (int i = from; i < length; ++i)
            {
                sum += y[(size_t) i] * y[(size_t) i];

                if (i >= from + window)
                    sum -= y[(size_t) (i - window)] * y[(size_t) (i - window)];

                if (i >= from + window - 1)
                    loudest = juce::jmax (loudest, sum / window);
            }

            return std::sqrt (juce::jmax (0.0, loudest));
        };

        auto gainFor = [&] (double level)
        {
            if (level <= 1.0e-6)
                return 1.0;

            const auto byDb = (NoteRender::normalizeTargetDb - juce::Decibels::gainToDecibels (level)) * request.normalize / 100.0;
            return (double) juce::Decibels::decibelsToGain (juce::jlimit (-NoteRender::normalizeMaxCutDb, NoteRender::normalizeMaxBoostDb, byDb));
        };

        // The note's own sound, from its preutterance point on, is leveled
        // by itself; what comes before -- in a VCV recording ("o う") the
        // vowel before, often far louder than its own -- by the whole, as
        // it was. Leveled all by the whole, a quiet own vowel stayed quiet
        // and the next recording, its own vowel leveled, came in 15 dB up:
        // a crescendo across the join. Leveled all by its own, the vowel
        // before was boosted as much, a burst. The two gains meet over the
        // 40 ms before the point, where the recording turns to its own vowel.
        // Too little after the point to measure (a step that ends there):
        // the whole of it throughout.
        const auto ownFrom = juce::jlimit (0, length, (int) std::llround (request.preutterMs * 0.001 * fs));
        headGain *= gainFor (loudestFrom (0));
        ownGain = length - ownFrom >= window ? (double) request.gain * gainFor (loudestFrom (ownFrom)) : headGain;
        rampTo = ownFrom;
        rampFrom = juce::jmax (0, ownFrom - (int) std::llround (0.04 * fs));
    }

    for (int i = 0; i < copied; ++i)
    {
        const auto a = i >= rampTo ? 1.0 : i < rampFrom ? 0.0 : (double) (i - rampFrom) / (double) juce::jmax (1, rampTo - rampFrom);
        out[i] = (float) (y[(size_t) i] * (headGain + (ownGain - headGain) * a));
    }

    // The crossfades with the notes either side: in over this one's overlap,
    // out under the next one's. Equal-gain: the two sides are the same voice
    // and largely in phase, so equal power would bulge in the middle.
    const auto fadeIn = juce::jmin (wanted, (int) std::llround (request.fadeInMs * 0.001 * fs));
    const auto fadeOut = juce::jmin (wanted, (int) std::llround (request.fadeOutMs * 0.001 * fs));

    for (int i = 0; i < fadeIn; ++i)
        out[i] *= (float) i / (float) fadeIn;

    for (int i = 0; i < fadeOut; ++i)
        out[wanted - 1 - i] *= (float) i / (float) fadeOut;

    return rendered;
}

std::optional<RawSample> readRawSample (const OtoEntry& entry, juce::String& error)
{
    const auto fileLengthMs = fileLengthMsOf (entry.file);

    if (fileLengthMs <= 0.0)
    {
        error = "Cannot read " + entry.file.getFileName();
        return std::nullopt;
    }

    int fs = 44100;
    double unusedLength = 0.0;
    const auto x = readRegion (entry.file, entry.offsetMs, cutoffEndMs (entry, fileLengthMs), fs, unusedLength, error);

    if (x.empty())
        return std::nullopt;

    RawSample sample;
    sample.sampleRate = fs;
    sample.startMs = entry.consonantMs;
    sample.audio.setSize (1, (int) x.size());

    for (size_t i = 0; i < x.size(); ++i)
        sample.audio.setSample (0, (int) i, (float) x[i]);

    std::vector<double> times;
    auto f0 = estimateF0 (x, fs, times);
    f0.erase (std::remove_if (f0.begin(), f0.end(), [] (double hz) { return hz <= 0.0; }), f0.end());

    if (! f0.empty())
    {
        std::nth_element (f0.begin(), f0.begin() + (long) f0.size() / 2, f0.end());
        sample.hz = f0[f0.size() / 2];
    }

    return sample;
}

} // namespace carve::voice
