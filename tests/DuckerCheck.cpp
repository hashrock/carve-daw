#include "DuckerCheck.h"

#include <cstdio>
#include <optional>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

#include "plugins/DuckerDsp.h"

namespace carve::test
{

namespace
{
namespace ducker = plugins::ducker;

constexpr double sampleRate = 44100.0;
constexpr double tempo = 140.0;
constexpr int kickBeats = 8;           // a kick on every beat for two bars
constexpr double windowSeconds = 0.010;

struct Case
{
    // Measured on a tone lifted off zero, so that ducked over dry is the gain
    // at every sample; listened to on the plain one.
    bool offsetTone = true;
    bool kickAudible = false;     // muted, the render is the bass alone (the ducker ignores the mute)
    bool ducker = true;
    bool trigger = true;
    double depth = 80.0;          // %
    int sync = 0;
    double tempoChangeTo = 0.0;   // bpm from beat 4, 0 = none
};

ducker::Settings settingsFor (const Case& c)
{
    ducker::Settings s;
    s.depth = c.depth * 0.01;
    s.attackMs = 3.0;
    s.holdMs = 0.0;
    s.releaseMs = 200.0;
    s.sync = c.sync;
    s.curve = 0.0;
    return s;
}

// A held low note: 55 Hz and its first few harmonics, as a bass sounds.
constexpr double toneSeconds = 7.0;

juce::File bassTone (bool offset)
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory)
               .getChildFile (offset ? "carve-ducker-check-bass-offset.wav" : "carve-ducker-check-bass.wav");
}

bool writeBassTone (bool offset)
{
    juce::AudioBuffer<float> buffer (2, (int) (toneSeconds * sampleRate));

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto t = i / sampleRate;
        double v = 0.0;

        for (int harmonic = 1; harmonic <= 6; ++harmonic)
            v += std::sin (juce::MathConstants<double>::twoPi * 55.0 * harmonic * t) / harmonic;

        // Offset: 0.4 +- 0.19 at most, never near zero.
        const auto sample = offset ? 0.4 + 0.1 * v : 0.25 * v;
        buffer.setSample (0, i, (float) sample);
        buffer.setSample (1, i, (float) sample);
    }

    const auto file = bassTone (offset);
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> out (file.createOutputStream());

    if (out == nullptr)
        return false;

    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (out, juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate)
                                                                          .withNumChannels (2)
                                                                          .withBitsPerSample (32));
    return writer != nullptr && writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
}

model::Song makeSong (const Case& c)
{
    using namespace model;
    auto song = Song::create ("Ducker check");
    song.setTempo (tempo, nullptr);

    if (c.tempoChangeTo > 0.0)
        song.addTempoChange (4.0, c.tempoChangeTo, nullptr);

    auto kick = song.addGenerator ("Kick", Generator::gabberKickType, nullptr);
    auto kickPattern = kick.createPattern (nullptr, (double) kickBeats);

    for (int beat = 0; beat < kickBeats; ++beat)
        kickPattern.addNote ((double) beat, 0.25, 36, 127, nullptr);

    song.getPlaylist().addClip (kick, kickPattern, 0.0, nullptr);
    kick.setMuted (! c.kickAudible, nullptr);

    // The bass is a file rather than a synth: a synth's oscillators start
    // at a random phase, so two renders of it never match sample for sample,
    // and that is what the comparisons below need.
    auto bass = song.addGenerator ("Bass", Generator::audioType, nullptr);
    song.getPlaylist().addAudioClip (bass, bassTone (c.offsetTone), 0.0, toneSeconds, nullptr);

    if (c.ducker)
    {
        auto effect = bass.getEffectChain().addEffect (Effect::duckerType, nullptr, nullptr);
        const auto s = settingsFor (c);

        juce::ValueTree plugin ("PLUGIN");
        plugin.setProperty ("type", Effect::duckerType, nullptr);
        plugin.setProperty ("depth", c.depth, nullptr);
        plugin.setProperty ("attack", s.attackMs, nullptr);
        plugin.setProperty ("hold", s.holdMs, nullptr);
        plugin.setProperty ("release", s.releaseMs, nullptr);
        plugin.setProperty ("sync", s.sync, nullptr);
        plugin.setProperty ("curve", s.curve, nullptr);
        effect.setInternalState (plugin, nullptr);

        if (c.trigger)
            song.setDuckerTrigger (effect, kick.getId(), nullptr);
    }

    return song;
}

// When the kick's notes start, in seconds, from the song's own tempo map --
// independently of the engine's, which is what is being checked.
std::vector<ducker::Trigger> expectedTriggers (const model::Song& song)
{
    std::vector<ducker::Trigger> triggers;

    for (int beat = 0; beat < kickBeats; ++beat)
        triggers.push_back ({ song.secondsFromBeats (beat), 60.0 / song.getTempoAt (beat) });

    return triggers;
}

std::optional<juce::AudioBuffer<float>> readWav (const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));

    if (reader == nullptr)
        return std::nullopt;

    juce::AudioBuffer<float> buffer ((int) reader->numChannels, (int) reader->lengthInSamples);
    reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
    return buffer;
}

std::optional<juce::AudioBuffer<float>> renderCase (RenderSong& render, const Case& c, const juce::File& file)
{
    if (! render (makeSong (c), file, sampleRate))
        return std::nullopt;

    return readWav (file);
}

double rms (const juce::AudioBuffer<float>& b, int start, int length)
{
    double sum = 0.0;
    int n = 0;

    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = start; i < start + length && i < b.getNumSamples(); ++i, ++n)
            sum += (double) b.getSample (ch, i) * b.getSample (ch, i);

    return n > 0 ? std::sqrt (sum / n) : 0.0;
}

double maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumSamples() != b.getNumSamples() || a.getNumChannels() != b.getNumChannels())
        return 1.0e9;

    double worst = 0.0;

    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            worst = std::max (worst, (double) std::abs (a.getSample (ch, i) - b.getSample (ch, i)));

    return worst;
}

// The gain the ducker applied at each sample: ducked over unducked. The
// tone is lifted off zero, so the ratio means something at every sample.
std::vector<double> sampleGains (const juce::AudioBuffer<float>& ducked, const juce::AudioBuffer<float>& dry)
{
    std::vector<double> gains ((size_t) dry.getNumSamples(), -1.0);

    for (int i = 0; i < dry.getNumSamples() && i < ducked.getNumSamples(); ++i)
        if (std::abs (dry.getSample (0, i)) > 0.02f)
            gains[(size_t) i] = (double) ducked.getSample (0, i) / dry.getSample (0, i);

    return gains;
}

// The first sample at or after `from` where the gain is below `level`.
int firstBelow (const std::vector<double>& gains, int from, int to, double level)
{
    for (int i = std::max (0, from); i < to && i < (int) gains.size(); ++i)
        if (gains[(size_t) i] >= 0.0 && gains[(size_t) i] < level)
            return i;

    return -1;
}

// The first sample after `from` where the gain is back above `level`.
int firstAbove (const std::vector<double>& gains, int from, int to, double level)
{
    for (int i = std::max (0, from); i < to && i < (int) gains.size(); ++i)
        if (gains[(size_t) i] >= level)
            return i;

    return -1;
}

double minGain (const std::vector<double>& gains, int from, int to)
{
    double lowest = 1.0e9;

    for (int i = std::max (0, from); i < to && i < (int) gains.size(); ++i)
        if (gains[(size_t) i] >= 0.0)
            lowest = std::min (lowest, gains[(size_t) i]);

    return lowest;
}

struct Report
{
    int failures = 0;

    void check (const juce::String& name, double measured, double low, double high, const juce::String& unit)
    {
        const bool ok = measured >= low && measured <= high;
        failures += ok ? 0 : 1;
        std::printf ("  %-4s %-62s %10.4f %-3s  [%g .. %g]\n", ok ? "ok" : "FAIL", name.toRawUTF8(), measured,
                     unit.toRawUTF8(), low, high);
    }

    void fail (const juce::String& name)
    {
        ++failures;
        std::printf ("  FAIL %s\n", name.toRawUTF8());
    }
};

int samples (double seconds)  { return (int) std::lround (seconds * sampleRate); }

// The dips of one ducked render against its dry twin: where each starts,
// how deep it goes, when it is back, and the 10 ms level series against
// what the DSP predicts. Appends the series to csv.
void checkDips (Report& report, const juce::String& label, const Case& c,
                const juce::AudioBuffer<float>& ducked, const juce::AudioBuffer<float>& dry,
                juce::String& csv)
{
    const auto settings = settingsFor (c);
    const auto song = makeSong (c);
    const auto triggers = expectedTriggers (song);
    const auto gains = sampleGains (ducked, dry);

    double worstOnset = 0.0, worstDepth = 0.0, worstReturn = 0.0;

    // Skip the first note: the synth's own attack is still rising under it.
    for (size_t k = 1; k < triggers.size(); ++k)
    {
        const auto at = samples (triggers[k].time);
        const auto next = k + 1 < triggers.size() ? samples (triggers[k + 1].time) : at + samples (0.4);

        // Onset: where the gain first falls below 0.9, against where the
        // DSP's own shape crosses 0.9 after the note.
        const auto onset = firstBelow (gains, at - samples (0.02), next, 0.9);
        const auto attack = settings.attackMs * 0.001;
        const auto expectedOnset = at + samples (attack * (0.1 / settings.depth));

        if (onset < 0)
        {
            report.fail (label + ": no dip after kick " + juce::String ((int) k));
            continue;
        }

        worstOnset = std::max (worstOnset, std::abs ((onset - expectedOnset) / sampleRate * 1000.0));
        worstDepth = std::max (worstDepth, std::abs (minGain (gains, at, at + samples (0.03)) - (1.0 - settings.depth)));

        // Back to 0.95: with a straight release that is 15/16 of the way
        // through it (1 - 0.0625 * depth... at depth 0.8, a reduction of 0.05).
        const auto release = ducker::releaseSeconds (settings, triggers[k].secondsPerBeat);
        const auto remaining = 0.05 / settings.depth;
        const auto expectedBack = at + samples (attack + settings.holdMs * 0.001 + release * (1.0 - remaining));
        const auto back = firstAbove (gains, at + samples (attack + 0.001), next, 0.95);

        if (back < 0)
            report.fail (label + ": gain never came back after kick " + juce::String ((int) k));
        else
            worstReturn = std::max (worstReturn, std::abs ((back - expectedBack) / sampleRate * 1000.0));
    }

    report.check (label + ": dip starts on the kick note (worst error)", worstOnset, 0.0, 1.0, "ms");
    report.check (label + ": dip depth vs 1 - depth (worst error)", worstDepth, 0.0, 0.02, "");
    report.check (label + ": back to -0.45 dB when the release says (worst)", worstReturn, 0.0, 3.0, "ms");

    // The strongest form: the dry render put through the DSP offline, with
    // the note times taken from the song's tempo map, in the engine's block
    // size. Equal to what the engine wrote means the sync handed the plugin
    // the right times and the engine the right song positions.
    juce::AudioBuffer<float> offline (dry);
    {
        ducker::Processor processor;
        processor.reset (sampleRate);

        for (int start = 0; start < offline.getNumSamples(); start += 512)
        {
            const auto n = std::min (512, offline.getNumSamples() - start);
            float* channels[] { offline.getWritePointer (0, start), offline.getWritePointer (1, start) };
            processor.process (settings, &triggers, true, start / sampleRate, channels, 2, n);
        }
    }

    const auto engineVsOffline = maxDifference (ducked, offline);
    report.check (label + ": engine output vs the DSP run offline (max sample diff)", engineVsOffline, 0.0, 1.0e-4, "");

    // The 10 ms level series.
    double worstLevel = 0.0;
    const auto window = samples (windowSeconds);
    const auto end = samples (triggers.back().time + 0.4);

    for (int start = 0; start + window <= end; start += window)
    {
        const auto dryLevel = rms (dry, start, window), duckedLevel = rms (ducked, start, window);

        const auto predicted = dryLevel > 1.0e-3 ? rms (offline, start, window) / dryLevel : 1.0;
        const auto ratio = dryLevel > 1.0e-3 ? duckedLevel / dryLevel : 1.0;

        if (start >= samples (triggers[1].time) - window && dryLevel > 1.0e-3)
            worstLevel = std::max (worstLevel, std::abs (ratio - predicted));

        csv << label << "," << juce::String (start / sampleRate, 3) << ","
            << juce::String (juce::Decibels::gainToDecibels (dryLevel, -120.0), 2) << ","
            << juce::String (juce::Decibels::gainToDecibels (duckedLevel, -120.0), 2) << ","
            << juce::String (ratio, 4) << "," << juce::String (predicted, 4) << "\n";
    }

    report.check (label + ": 10 ms RMS ratio vs the DSP run offline (worst)", worstLevel, 0.0, 0.001, "");
}

void printSeries (const juce::AudioBuffer<float>& ducked, const juce::AudioBuffer<float>& dry,
                  const std::vector<ducker::Trigger>& triggers, double from, double to)
{
    std::printf ("\n    time    bass dry   bass ducked   ratio   (10 ms RMS; * = kick note)\n");
    const auto window = samples (windowSeconds);

    for (int start = samples (from); start < samples (to); start += window)
    {
        const auto t = start / sampleRate;
        const bool kick = std::any_of (triggers.begin(), triggers.end(),
                                       [&] (const auto& k) { return k.time >= t && k.time < t + windowSeconds; });
        const auto dryLevel = rms (dry, start, window), duckedLevel = rms (ducked, start, window);
        const auto ratio = dryLevel > 1.0e-3 ? duckedLevel / dryLevel : 1.0;

        std::printf ("  %s %6.3f  %6.1f dB  %8.1f dB   %5.3f  %s\n", kick ? "*" : " ", t,
                     juce::Decibels::gainToDecibels (dryLevel, -120.0),
                     juce::Decibels::gainToDecibels (duckedLevel, -120.0), ratio,
                     juce::String::repeatedString ("#", juce::roundToInt (ratio * 40.0)).toRawUTF8());
    }

    std::printf ("\n");
}
} // namespace

int runDuckerChecks (RenderSong render, const juce::File& outputFolder)
{
    Report report;
    outputFolder.createDirectory();

    auto file = [&outputFolder] (const char* name) { return outputFolder.getChildFile (name); };

    Case dryCase;      dryCase.ducker = false;
    Case ducked;
    Case noTrigger;    noTrigger.trigger = false;
    Case zeroDepth;    zeroDepth.depth = 0.0;
    Case mix;          mix.kickAudible = true; mix.offsetTone = false;
    Case mixDry;       mixDry.kickAudible = true; mixDry.ducker = false; mixDry.offsetTone = false;
    Case listen;       listen.offsetTone = false;
    Case tempoDry;     tempoDry.ducker = false; tempoDry.tempoChangeTo = 90.0;
    Case tempoSynced;  tempoSynced.sync = 3; tempoSynced.tempoChangeTo = 90.0;   // an eighth note

    std::printf ("Ducker: a Kick Designer on every beat at %g bpm, a held bass note under it\n", tempo);

    if (! writeBassTone (true) || ! writeBassTone (false))
    {
        report.fail ("could not write the bass tone");
        return report.failures;
    }

    const auto dry = renderCase (render, dryCase, file ("bass-dry.wav"));
    const auto duck = renderCase (render, ducked, file ("bass-ducked.wav"));
    const auto none = renderCase (render, noTrigger, file ("bass-no-trigger.wav"));
    const auto zero = renderCase (render, zeroDepth, file ("bass-depth-0.wav"));
    const auto mixed = renderCase (render, mix, file ("mix-ducked.wav"));
    const auto listened = renderCase (render, listen, file ("bass-ducked-listen.wav"));
    const auto mixedDry = renderCase (render, mixDry, file ("mix-dry.wav"));
    const auto tempoDryRender = renderCase (render, tempoDry, file ("tempo-bass-dry.wav"));
    const auto tempoSyncedRender = renderCase (render, tempoSynced, file ("tempo-bass-ducked-eighth.wav"));

    if (! dry || ! duck || ! none || ! zero || ! mixed || ! listened || ! mixedDry || ! tempoDryRender || ! tempoSyncedRender)
    {
        report.fail ("a render failed");
        return report.failures;
    }

    report.check ("no trigger: identical to no ducker (max sample difference)", maxDifference (*none, *dry), 0.0, 0.0, "");
    report.check ("depth 0: identical to no ducker (max sample difference)", maxDifference (*zero, *dry), 0.0, 0.0, "");

    juce::String csv ("case,time,bass dry dB,bass ducked dB,ratio,predicted\n");
    checkDips (report, "140 bpm, 200 ms", ducked, *duck, *dry, csv);
    checkDips (report, "140 -> 90 bpm, 1/8 synced", tempoSynced, *tempoSyncedRender, *tempoDryRender, csv);

    // The synced release really is an eighth at each tempo: 214 ms before
    // the change, 333 ms after.
    {
        const auto song = makeSong (tempoSynced);
        const auto triggers = expectedTriggers (song);
        const auto gains = sampleGains (*tempoSyncedRender, *tempoDryRender);

        auto measuredRelease = [&] (size_t k)
        {
            const auto at = samples (triggers[k].time);
            const auto back = firstAbove (gains, at + samples (0.004), at + samples (0.6), 0.95);
            return back < 0 ? -1.0 : ((back - at) / sampleRate - 0.003) / (1.0 - 0.05 / 0.8) * 1000.0;
        };

        report.check ("1/8 release at 140 bpm (expect 214.3)", measuredRelease (2), 211.0, 218.0, "ms");
        report.check ("1/8 release at 90 bpm (expect 333.3)", measuredRelease (6), 330.0, 337.0, "ms");
    }

    // Audible: the mix with the kick, ducked against not.
    {
        const auto song = makeSong (mix);
        const auto triggers = expectedTriggers (song);
        const auto from = samples (triggers[2].time - 0.02), length = samples (0.05);
        const auto hitDucked = rms (*mixed, from, length), hitDry = rms (*mixedDry, from, length);
        std::printf ("  ..   mix around kick 3: %.1f dB ducked, %.1f dB not (the kick on top either way)\n",
                     juce::Decibels::gainToDecibels (hitDucked), juce::Decibels::gainToDecibels (hitDry));
    }

    printSeries (*duck, *dry, expectedTriggers (makeSong (ducked)), expectedTriggers (makeSong (ducked))[2].time - 0.03,
                 expectedTriggers (makeSong (ducked))[3].time + 0.02);

    file ("levels.csv").replaceWithText (csv);
    std::printf ("WAVs and levels.csv in %s\n", outputFolder.getFullPathName().toRawUTF8());
    std::printf ("%s: %d failed\n", report.failures == 0 ? "PASS" : "FAIL", report.failures);
    return report.failures;
}

} // namespace carve::test
