#include "WavetableAnalysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include "kernels/wavetable/RustWavetableEngine.h"
#include "kernels/wavetable/WavetableDsp.h"
#include "kernels/wavetable/WavetableParams.h"

namespace carve::test
{

namespace
{
    namespace wt = kernels::wt;

    constexpr double fs = 48000.0;
    constexpr int note = 48;   // C3
    constexpr int numPoints = 65;
    // What the oscillator keeps of a table at C3: the most of 512, 256... whose
    // top stays under 30 kHz (carve-core's level_for_increment).
    constexpr int harmonics = 128;
    const double f0 = 440.0 * std::pow (2.0, (note - 69) / 12.0);

    // A-weighting, as a gain.
    double aWeight (double f)
    {
        const double f2 = f * f;
        const double ra = (12194.0 * 12194.0 * f2 * f2)
                          / ((f2 + 20.6 * 20.6) * std::sqrt ((f2 + 107.7 * 107.7) * (f2 + 737.9 * 737.9)) * (f2 + 12194.0 * 12194.0));
        return ra * std::pow (10.0, 2.0 / 20.0);
    }

    double toDb (double power)  { return 10.0 * std::log10 (std::max (1.0e-20, power)); }

    struct Point
    {
        std::vector<double> magnitude;   // harmonic 1..H at [h]
        double rms = 0.0, loudnessDb = 0.0, brightness = 0.0;   // brightness: log2 of centroid / f0
    };

    struct Analysis
    {
        int index = 0;
        juce::String name, category, slug;
        int frames = 0;
        std::vector<Point> points;
        std::vector<double> flux;        // between neighbouring points, dB
        std::vector<double> dips;        // at each pair of frames' midpoint, dB against their mean level
        double brightnessRange = 0.0, brightnessNet = 0.0, monotonic = 0.0;
        double loudnessRange = 0.0, path = 0.0, unevenness = 0.0, maxDip = 0.0;
        double correlation = 0.0;        // brightness against loudness along Position
        juce::StringArray flags;
    };

    // The table at Position p, whole: measure() takes only the harmonics the
    // oscillator reads at C3.
    std::vector<float> frameAt (const wt::Table& table, double p)
    {
        const double x = p * (table.numFrames - 1);
        const int a = juce::jlimit (0, table.numFrames - 1, (int) x);
        const int b = std::min (a + 1, table.numFrames - 1);
        const auto t = (float) (x - a);
        std::vector<float> out ((size_t) wt::frameSize);
        const float* fa = table.raw.data() + (size_t) a * wt::frameSize;
        const float* fb = table.raw.data() + (size_t) b * wt::frameSize;

        for (int i = 0; i < wt::frameSize; ++i)
            out[(size_t) i] = fa[i] + (fb[i] - fa[i]) * t;

        return out;
    }

    Point measure (const std::vector<float>& wave)
    {
        juce::dsp::FFT fft (11);
        std::vector<float> buffer (2 * (size_t) wt::frameSize, 0.0f);
        std::copy (wave.begin(), wave.end(), buffer.begin());
        fft.performRealOnlyForwardTransform (buffer.data(), true);

        Point p;
        p.magnitude.assign ((size_t) harmonics + 1, 0.0);
        double power = 0.0, weighted = 0.0, centroid = 0.0;

        for (int h = 1; h <= harmonics; ++h)
        {
            const double re = buffer[(size_t) (2 * h)], im = buffer[(size_t) (2 * h + 1)];
            const double m = 2.0 * std::sqrt (re * re + im * im) / wt::frameSize;
            p.magnitude[(size_t) h] = m;
            const double hp = 0.5 * m * m;
            power += hp;
            centroid += h * hp;
            weighted += hp * std::pow (aWeight (h * f0), 2.0);
        }

        p.rms = std::sqrt (power);
        p.loudnessDb = toDb (weighted);
        p.brightness = power > 0.0 ? std::log2 (centroid / power) : 0.0;
        return p;
    }

    wt::rust::LoadedTable factoryTable (int index)
    {
        juce::ValueTree state ("PLUGIN");
        state.setProperty (wt::ids::oscTable (0), index, nullptr);
        return wt::rust::loadTable (state, 0);
    }

    Analysis analyse (int index)
    {
        Analysis a;
        a.index = index;
        a.name = wt::getFactoryTableName (index);
        a.category = wt::getFactoryTableCategory (index);
        a.slug = juce::String (index + 1).paddedLeft ('0', 2) + "-"
                 + a.name.toLowerCase().replaceCharacters (" :&", "--n").retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789-");

        const auto table = factoryTable (index).view;
        a.frames = table->numFrames;

        for (int i = 0; i < numPoints; ++i)
            a.points.push_back (measure (frameAt (*table, (double) i / (numPoints - 1))));

        // The spectrum's change from one point to the next: the RMS of the
        // per-harmonic level change in dB, low harmonics counting more (1/h),
        // and anything 60 dB under the table's loudest harmonic as silence.
        double top = 0.0;

        for (const auto& p : a.points)
            for (auto m : p.magnitude)
                top = std::max (top, m);

        const double floor = top * 1.0e-3;

        for (int i = 1; i < numPoints; ++i)
        {
            double sum = 0.0, weights = 0.0;

            for (int h = 1; h <= harmonics; ++h)
            {
                const double x = 20.0 * std::log10 (std::max (floor, a.points[(size_t) i - 1].magnitude[(size_t) h]));
                const double y = 20.0 * std::log10 (std::max (floor, a.points[(size_t) i].magnitude[(size_t) h]));
                const double w = 1.0 / h;
                sum += w * (y - x) * (y - x);
                weights += w;
            }

            a.flux.push_back (std::sqrt (sum / weights));
        }

        // Crossfading two frames halfway: how far the level falls under theirs.
        for (int f = 0; f + 1 < table->numFrames; ++f)
        {
            const auto fa = frameAt (*table, (double) f / (table->numFrames - 1));
            const auto fb = frameAt (*table, (double) (f + 1) / (table->numFrames - 1));
            const auto mid = frameAt (*table, (f + 0.5) / (table->numFrames - 1));
            const double expected = 0.5 * (measure (fa).rms + measure (fb).rms);
            a.dips.push_back (expected > 1.0e-9 ? 20.0 * std::log10 (std::max (1.0e-9, measure (mid).rms) / expected) : 0.0);
        }

        // Summaries.
        double bMin = 1e9, bMax = -1e9, lMin = 1e9, lMax = -1e9;

        for (const auto& p : a.points)
        {
            bMin = std::min (bMin, p.brightness); bMax = std::max (bMax, p.brightness);
            lMin = std::min (lMin, p.loudnessDb); lMax = std::max (lMax, p.loudnessDb);
        }

        a.brightnessRange = bMax - bMin;
        a.brightnessNet = a.points.back().brightness - a.points.front().brightness;
        a.loudnessRange = lMax - lMin;

        int agree = 0, counted = 0;

        for (int i = 1; i < numPoints; ++i)
        {
            const double step = a.points[(size_t) i].brightness - a.points[(size_t) i - 1].brightness;

            if (std::abs (step) < 0.002)
                continue;

            ++counted;

            if ((step > 0.0) == (a.brightnessNet > 0.0))
                ++agree;
        }

        a.monotonic = counted > 0 ? (double) agree / counted : 1.0;

        auto sorted = a.flux;
        std::sort (sorted.begin(), sorted.end());

        for (auto f : a.flux)
            a.path += f;

        const double median = sorted[sorted.size() / 2];
        a.unevenness = sorted.back() / std::max (0.05, median);

        for (auto d : a.dips)
            a.maxDip = std::min (a.maxDip, d);

        {
            double mb = 0, ml = 0;
            for (const auto& p : a.points) { mb += p.brightness; ml += p.loudnessDb; }
            mb /= numPoints; ml /= numPoints;
            double sbl = 0, sbb = 0, sll = 0;
            for (const auto& p : a.points)
            {
                sbl += (p.brightness - mb) * (p.loudnessDb - ml);
                sbb += (p.brightness - mb) * (p.brightness - mb);
                sll += (p.loudnessDb - ml) * (p.loudnessDb - ml);
            }
            a.correlation = sbb > 1e-12 && sll > 1e-12 ? sbl / std::sqrt (sbb * sll) : 0.0;
        }

        // A first listen's worth of flags. Rough: the ears decide.
        // Little change: neither the balance of the spectrum (a smooth tilt
        // moves the centroid a long way in small steps) nor its detail
        // (formants, notches, partials coming and going) moves much.
        if (a.brightnessRange < 0.5 && a.path < 40.0)
            a.flags.add ("little change");

        if (a.unevenness > 8.0)
            a.flags.add ("uneven steps");

        if (a.loudnessRange > 8.0)
            a.flags.add ("loudness swings " + juce::String (a.loudnessRange, 1) + " dB");

        if (a.maxDip < -2.0)
            a.flags.add ("crossfade dip " + juce::String (a.maxDip, 1) + " dB");

        if (a.monotonic < 0.75 && a.brightnessRange > 0.3)
            a.flags.add ("brightness goes back and forth");

        if (a.monotonic >= 0.85 && a.brightnessNet > 0.5 && a.correlation > 0.3)
            a.flags.add ("suits velocity");

        return a;
    }

    //==========================================================================
    bool writeWav (const juce::File& file, const std::vector<float>& left, const std::vector<float>& right)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());

        if (stream == nullptr)
            return false;

        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.get(), fs, 2, 24, {}, 0));

        if (writer == nullptr)
            return false;

        (void) stream.release();   // the writer owns it now
        const float* channels[] { left.data(), right.data() };
        return writer->writeFromFloatArrays (channels, 2, (int) left.size());
    }

    wt::Settings plainSettings()
    {
        wt::Settings s;
        s.osc[0].voices = 1;
        s.osc[0].randomPhase = 0.0f;
        s.osc[0].position = 0.0f;
        s.osc[1].on = false;
        s.amp = { 0.005f, 0.1f, 1.0f, 0.25f };
        return s;
    }

    // Renders in small blocks, letting `update` move the settings before each.
    template <typename Update>
    void render (wt::rust::Engine& synth, std::vector<float>& l, std::vector<float>& r, Update&& update)
    {
        constexpr int block = 64;

        for (int start = 0; start < (int) l.size(); start += block)
        {
            update (start);
            synth.render (l.data() + start, r.data() + start, std::min (block, (int) l.size() - start));
        }
    }

    bool renderSweep (const wt::rust::RustTable& table, const juce::File& file)
    {
        wt::rust::Engine synth;
        synth.prepare (fs);
        synth.setTables (&table, nullptr);
        auto settings = plainSettings();
        synth.setSettings (settings);

        const int length = (int) (8.6 * fs), sweep = (int) (7.5 * fs), release = (int) (8.0 * fs);
        std::vector<float> l ((size_t) length), r ((size_t) length);
        synth.handle (juce::MidiMessage::noteOn (1, note, 0.8f));

        render (synth, l, r, [&] (int at)
        {
            settings.osc[0].position = juce::jlimit (0.0f, 1.0f, (float) (at - (int) (0.25 * fs)) / (float) sweep);
            synth.setSettings (settings);

            if (at >= release && at < release + 64)
                synth.handle (juce::MidiMessage::noteOff (1, note));
        });

        return writeWav (file, l, r);
    }

    bool renderVelocities (const wt::rust::RustTable& table, const juce::File& file)
    {
        wt::rust::Engine synth;
        synth.prepare (fs);
        synth.setTables (&table, nullptr);
        auto settings = plainSettings();
        settings.mod[0] = { wt::srcVelocity, wt::dstAPosition, 1.0f };
        synth.setSettings (settings);

        const int hit = (int) (0.5 * fs), gate = (int) (0.4 * fs);
        const int velocities[] { 16, 32, 48, 64, 80, 96, 112, 127 };
        const int length = hit * 8 + (int) (0.4 * fs);
        std::vector<float> l ((size_t) length), r ((size_t) length);

        render (synth, l, r, [&] (int at)
        {
            const int i = at / hit, within = at % hit;

            if (i < 8 && within < 64)
                synth.handle (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocities[i]));
            else if (i < 8 && within >= gate && within < gate + 64)
                synth.handle (juce::MidiMessage::noteOff (1, note));
        });

        return writeWav (file, l, r);
    }

    //==========================================================================
    juce::String escape (const juce::String& s)  { return s.replace ("&", "&amp;").replace ("<", "&lt;"); }

    juce::String svgFor (const Analysis& a)
    {
        constexpr int w = 320, h = 90;
        juce::String svg;
        svg << "<svg width='" << w << "' height='" << h << "' viewBox='0 0 " << w << " " << h << "'>"
            << "<rect width='" << w << "' height='" << h << "' fill='#1b1b20' rx='3'/>";

        // Step change as bars along the bottom, 0..6 dB.
        const double bw = (double) w / (double) a.flux.size();

        for (size_t i = 0; i < a.flux.size(); ++i)
        {
            const double bh = std::min (1.0, a.flux[i] / 6.0) * 30.0;
            svg << "<rect x='" << juce::String ((double) i * bw, 1) << "' y='" << juce::String (h - bh, 1) << "' width='"
                << juce::String (std::max (1.0, bw - 1.0), 1) << "' height='" << juce::String (bh, 1) << "' fill='#4a4a58'/>";
        }

        auto polyline = [&] (auto value, double lo, double hi, const char* colour)
        {
            svg << "<polyline fill='none' stroke='" << colour << "' stroke-width='1.6' points='";

            for (size_t i = 0; i < a.points.size(); ++i)
            {
                const double x = (double) i / (double) (a.points.size() - 1) * (w - 8) + 4;
                const double v = juce::jlimit (0.0, 1.0, (value (a.points[i]) - lo) / (hi - lo));
                svg << juce::String (x, 1) << "," << juce::String (h - 6 - v * (h - 12), 1) << " ";
            }

            svg << "'/>";
        };

        // Brightness 0..6 octaves over the fundamental; loudness 24 dB under its loudest.
        double lMax = -1e9;
        for (const auto& p : a.points) lMax = std::max (lMax, p.loudnessDb);

        polyline ([] (const Point& p) { return p.brightness; }, 0.0, 6.0, "#6fc3ef");
        polyline ([] (const Point& p) { return p.loudnessDb; }, lMax - 24.0, lMax, "#e0a24f");
        svg << "</svg>";
        return svg;
    }

    juce::String report (const std::vector<Analysis>& all)
    {
        juce::String html;
        html << "<!DOCTYPE html><html><head><meta charset='utf-8'><title>Wavetable analysis</title><style>"
             << "body{background:#232327;color:#d8d8e0;font:14px -apple-system,sans-serif;margin:24px}"
             << "h1{font-size:20px}h2{color:#e0a24f;font-size:16px;margin:28px 0 8px}"
             << ".t{display:grid;grid-template-columns:200px 330px 1fr;gap:12px;align-items:center;padding:10px;border-bottom:1px solid #333}"
             << ".n{font-weight:600}.c{color:#8a8a94;font-size:12px}.f{display:inline-block;background:#3a3a42;border-radius:9px;padding:1px 8px;margin:2px;font-size:12px}"
             << ".good{background:#2f5a3a}.m{font-size:12px;color:#aaa;line-height:1.6}audio{height:30px;width:280px;display:block;margin:3px 0}"
             << ".legend span{margin-right:16px}</style></head><body>"
             << "<h1>Wavetable: how each table moves along Position</h1>"
             << "<p class='legend'><span style='color:#6fc3ef'>&#9644; brightness</span><span style='color:#e0a24f'>&#9644; loudness (A-weighted, 24 dB span)</span>"
             << "<span style='color:#8a8a94'>&#9646; spectral change per step</span></p>"
             << "<p class='c'>C3, 48 kHz, the band-limited frames the oscillator reads, 65 positions. Brightness: spectral centroid in octaves over the fundamental (0-6). "
             << "Path: total spectral change from end to end. Unevenness: the biggest step against the median. Flags are a guide for listening, not a verdict.</p>";

        juce::String category;

        for (const auto& a : all)
        {
            if (a.category != category)
            {
                category = a.category;
                html << "<h2>" << escape (category) << "</h2>";
            }

            html << "<div class='t'><div><div class='n'>" << (a.index + 1) << ". " << escape (a.name) << "</div><div class='c'>"
                 << a.frames << " frames</div><div>";

            for (const auto& flag : a.flags)
                html << "<span class='f" << (flag == "suits velocity" ? " good" : "") << "'>" << escape (flag) << "</span>";

            html << "</div></div>" << svgFor (a) << "<div><div class='m'>"
                 << "brightness " << juce::String (a.points.front().brightness, 2) << " &rarr; " << juce::String (a.points.back().brightness, 2)
                 << " oct (range " << juce::String (a.brightnessRange, 2) << ", monotonic " << juce::roundToInt (a.monotonic * 100) << "%)"
                 << " &middot; loudness range " << juce::String (a.loudnessRange, 1) << " dB"
                 << " &middot; path " << juce::String (a.path, 0) << " &middot; unevenness " << juce::String (a.unevenness, 1)
                 << " &middot; max dip " << juce::String (a.maxDip, 1) << " dB</div>"
                 << "sweep<audio controls preload='none' src='" << a.slug << "-sweep.wav'></audio>"
                 << "velocity 16&rarr;127<audio controls preload='none' src='" << a.slug << "-velocity.wav'></audio></div></div>";
        }

        html << "</body></html>";
        return html;
    }
} // namespace

int runWavetableAnalysis (const juce::File& folder)
{
    if (! folder.createDirectory())
        return 1;

    std::vector<Analysis> all;

    std::printf ("%-3s %-20s %-11s %6s %6s %5s %6s %6s %6s  %s\n", "#", "table", "category", "bright", "range", "mono", "loud", "path", "uneven", "flags");

    for (int i = 0; i < wt::getNumFactoryTables(); ++i)
    {
        auto a = analyse (i);
        const auto table = factoryTable (i).synth;

        if (! renderSweep (*table, folder.getChildFile (a.slug + "-sweep.wav"))
             || ! renderVelocities (*table, folder.getChildFile (a.slug + "-velocity.wav")))
            return 1;

        std::printf ("%-3d %-20s %-11s %6.2f %6.2f %4d%% %6.1f %6.0f %6.1f  %s\n", i + 1, a.name.toRawUTF8(), a.category.toRawUTF8(),
                     a.brightnessNet, a.brightnessRange, juce::roundToInt (a.monotonic * 100), a.loudnessRange, a.path, a.unevenness,
                     a.flags.joinIntoString (", ").toRawUTF8());
        std::fflush (stdout);
        all.push_back (std::move (a));
    }

    const auto html = folder.getChildFile ("report.html");
    html.replaceWithText (report (all));
    std::printf ("\nReport: %s\n", html.getFullPathName().toRawUTF8());
    return 0;
}

}
