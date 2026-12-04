// The UTAU singer's note synthesis (src/voice/VoiceSynth.h): that a note is
// sung from a recording, and that the WORLD analyses kept for re-use stay
// within their budget in bytes.

#include <catch2/catch_test_macros.hpp>

#include <juce_audio_formats/juce_audio_formats.h>

#include "voice/VoiceSynth.h"
#include "voice/Voicebank.h"

namespace
{

using namespace carve::voice;

// A folder of sung-ish recordings: a harmonic tone with a little noise, one
// per file, `seconds` long.
struct TempRecordings
{
    TempRecordings (int count, double seconds)
    {
        folder.createDirectory();
        juce::Random random (3);

        for (int i = 0; i < count; ++i)
        {
            const auto file = folder.getChildFile ("tone" + juce::String (i) + ".wav");
            const auto samples = (int) (seconds * fs);
            juce::AudioBuffer<float> buffer (1, samples);
            const auto hz = 180.0 + 20.0 * i;

            for (int n = 0; n < samples; ++n)
            {
                double v = 0.0;

                for (int h = 1; h <= 8; ++h)
                    v += std::sin (juce::MathConstants<double>::twoPi * hz * h * n / fs) / h;

                buffer.setSample (0, n, (float) (0.2 * v + 0.01 * (random.nextFloat() - 0.5f)));
            }

            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
            REQUIRE (stream != nullptr);
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (fs)
                                                                                    .withNumChannels (1)
                                                                                    .withBitsPerSample (16));
            REQUIRE (writer != nullptr);
            writer->writeFromAudioSampleBuffer (buffer, 0, samples);

            OtoEntry entry;
            entry.alias = "t" + juce::String (i);
            entry.file = file;
            entry.offsetMs = 20.0;
            entry.consonantMs = 60.0;
            entry.preutterMs = 40.0;
            entry.cutoffMs = -(seconds * 1000.0 - 40.0);   // negative: from the offset
            entries.push_back (entry);
        }
    }

    ~TempRecordings()  { folder.deleteRecursively(); }

    static constexpr double fs = 44100.0;
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getNonexistentChildFile ("carve-voicesynth-test", "", false);
    std::vector<OtoEntry> entries;
};

NoteRender noteFor (const OtoEntry& entry)
{
    NoteRender request;
    request.entry = entry;
    request.preutterMs = entry.preutterMs;
    request.lengthMs = 400.0;
    request.noteLengthMs = 360.0;
    request.targetHz = 220.0;
    return request;
}

} // namespace

TEST_CASE ("a note is sung from its recording", "[voicesynth]")
{
    clearAnalysisCache();
    TempRecordings recordings (1, 0.5);

    juce::String error;
    const auto rendered = renderNote (noteFor (recordings.entries[0]), error);
    REQUIRE (rendered.has_value());
    CHECK (error.isEmpty());

    const auto& audio = rendered->audio;
    REQUIRE (audio.getNumSamples() > (int) (0.3 * TempRecordings::fs));
    CHECK (audio.getMagnitude (0, 0, audio.getNumSamples()) > 0.01f);

    for (int n = 0; n < audio.getNumSamples(); ++n)
        REQUIRE (std::isfinite (audio.getSample (0, n)));

    // Sung again, from the kept analysis: the same note exactly.
    CHECK (getAnalysisCacheStats().entries == 1);
    const auto again = renderNote (noteFor (recordings.entries[0]), error);
    REQUIRE (again.has_value());
    CHECK (getAnalysisCacheStats().entries == 1);
    REQUIRE (again->audio.getNumSamples() == audio.getNumSamples());

    for (int n = 0; n < audio.getNumSamples(); ++n)
        REQUIRE (again->audio.getSample (0, n) == audio.getSample (0, n));
}

TEST_CASE ("the kept analyses stay within their budget in bytes", "[voicesynth]")
{
    clearAnalysisCache();
    TempRecordings recordings (6, 0.5);
    juce::String error;

    // Half a second of recording is about 0.8 MB of analysis: a 2 MB budget
    // keeps two of them.
    setAnalysisCacheBudget ((size_t) 2 << 20);

    for (const auto& entry : recordings.entries)
        REQUIRE (renderNote (noteFor (entry), error).has_value());

    auto stats = getAnalysisCacheStats();
    CHECK (stats.budget == ((size_t) 2 << 20));
    CHECK (stats.bytes <= stats.budget);
    CHECK (stats.entries >= 1);
    CHECK (stats.entries < recordings.entries.size());

    // One analysis bigger than the whole budget is still kept: the note
    // being sung needs it.
    setAnalysisCacheBudget (1024);
    stats = getAnalysisCacheStats();
    CHECK (stats.entries == 1);
    CHECK (stats.bytes > stats.budget);

    // Back to the default, which keeps them all.
    setAnalysisCacheBudget (0);
    clearAnalysisCache();

    for (const auto& entry : recordings.entries)
        REQUIRE (renderNote (noteFor (entry), error).has_value());

    stats = getAnalysisCacheStats();
    CHECK (stats.entries == recordings.entries.size());
    CHECK (stats.bytes <= stats.budget);
    clearAnalysisCache();
}
