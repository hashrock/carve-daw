#include "VoiceSynth.h"

#include "SungPitch.h"

#include <limits>
#include <list>
#include <mutex>

#include <juce_audio_formats/juce_audio_formats.h>

#include <carve_singing.h>

namespace carve::voice
{

namespace
{
    // As far apart as carve-core reads a recording's frames.
    constexpr double framePeriodMs = 5.0;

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
        std::shared_ptr<const CarveRecording> analysis;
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

    // Nothing, with the reason in `error`, when WORLD cannot read it.
    std::shared_ptr<const CarveRecording> analyseCached (const juce::File& file, double startMs, double endMs,
                                                  const std::vector<double>& x, int fs, juce::String& error)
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

        char reason[256] = {};
        const std::shared_ptr<const CarveRecording> analysis (carve_recording_new (x.data(), (int) x.size(), fs, reason, sizeof (reason)),
                                                              [] (const CarveRecording* r) { carve_recording_free (const_cast<CarveRecording*> (r)); });

        if (analysis == nullptr)
        {
            error = juce::String::fromUTF8 (reason);
            return {};
        }

        const auto bytes = carve_recording_bytes (analysis.get());

        const std::lock_guard<std::mutex> lock (recentMutex);
        recentAnalyses.push_front ({ key, analysis, bytes });
        recentBytes += bytes;
        trimRecent();

        return analysis;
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
        stats.frames += carve_recording_frames (recent.analysis.get());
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

    int fs = 44100;
    double unusedLength = 0.0;
    const auto x = readRegion (entry.file, startMs, endMs, fs, unusedLength, error);

    if (x.size() < (size_t) (fs * 3 * framePeriodMs / 1000.0))
    {
        if (error.isEmpty())
            error = "Region too short in " + entry.file.getFileName();

        return std::nullopt;
    }

    const auto analysis = analyseCached (entry.file, startMs, endMs, x, fs, error);

    if (analysis == nullptr)
    {
        error = "Cannot analyse " + entry.file.getFileName() + ": " + error;
        return std::nullopt;
    }

    constexpr auto none = std::numeric_limits<double>::quiet_NaN();
    auto midiOf = [] (const std::optional<double>& hz) { return hz && *hz > 0.0 ? std::optional (sung::midiForHz (*hz)) : std::nullopt; };

    sung::Shape shape;
    shape.midi = sung::midiForHz (request.targetHz);
    shape.fromMidi = midiOf (request.fromHz);
    shape.glideMs = request.portamentoMs;
    shape.vibrato = request.vibrato;
    shape.vibratoHz = request.vibratoRate;
    shape.overshoot = request.overshoot;
    shape.scoop = request.scoop;
    shape.lengthMs = request.noteLengthMs;
    shape.beforeMidi = request.beforeMidi;
    shape.afterMidi = request.afterMidi;

    CarveSungNote note {};
    note.stretch = stretch;
    note.consonant_ms = juce::jmax (0.0, entry.consonantMs - shift);
    note.length_ms = request.lengthMs;
    note.preutter_ms = request.preutterMs;
    note.anchor_ms = request.anchorMs;
    note.fade_in_ms = request.fadeInMs;
    note.fade_out_ms = request.fadeOutMs;
    note.gain = (double) request.gain;
    note.shape = sung::toCore (shape);
    note.next_midi = midiOf (request.nextHz).value_or (none);
    note.next_start_ms = request.nextStartMs;
    note.next_glide_ms = request.nextGlideMs;
    note.pitch_cents = request.pitchCents.data();
    note.pitch_count = request.pitchCents.size();
    note.snap = request.snap;
    note.gender = request.gender;
    note.breath = request.breath;
    note.brightness = request.brightness;
    note.modulation = request.modulation;
    note.normalize = request.normalize;

    RenderedNote rendered;
    rendered.sampleRate = fs;
    rendered.audio.setSize (1, carve_sung_note_samples (request.lengthMs, fs));

    char reason[256] = {};

    if (! carve_sing_note (analysis.get(), &note, rendered.audio.getWritePointer (0), rendered.audio.getNumSamples(),
                           reason, sizeof (reason)))
    {
        error = "Cannot sing " + entry.file.getFileName() + ": " + juce::String::fromUTF8 (reason);
        return std::nullopt;
    }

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

    // Too short to find a pitch in is no error here: it plays as it is.
    sample.hz = carve_median_pitch (x.data(), (int) x.size(), fs);

    return sample;
}

} // namespace carve::voice
