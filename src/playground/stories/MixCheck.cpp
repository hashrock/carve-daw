// Mix Check's report (MixCheckView): carve-core's analysis JSON, here written
// by hand in its shape (carve-core's analysis.rs), at the window's size.

#include <cmath>
#include <vector>

#include "app/MixCheckView.h"
#include "playground/Story.h"

using namespace carve::app;

namespace
{
    // A four-track song whose kick and bass fight over the low band and
    // whose master clips where the drop comes in.
    const char* reportWithProblems = R"json({
      "sample_rate": 48000,
      "master": { "peak_db": 1.2, "clips": [
        { "start_beat": 32.0, "end_beat": 32.4, "peak_db": 1.2, "samples": 41, "notes": [] },
        { "start_beat": 48.0, "end_beat": 48.3, "peak_db": 0.6, "samples": 12, "notes": [] } ] },
      "tracks": [
        { "id": "k", "name": "Kick", "peak_db": 0.4, "clips": [
          { "start_beat": 32.0, "end_beat": 32.1, "peak_db": 0.4, "samples": 9, "notes": [36] } ] },
        { "id": "b", "name": "Bass", "peak_db": -3.1, "clips": [] },
        { "id": "p", "name": "Pad", "peak_db": -9.8, "clips": [] },
        { "id": "l", "name": "Lead", "peak_db": -6.5, "clips": [] } ],
      "overlaps": [
        { "band": "sub", "tracks": ["Kick", "Bass"], "ids": ["k", "b"], "start_beat": 16.0, "end_beat": 31.75, "levels_db": [-14.2, -16.9] },
        { "band": "low", "tracks": ["Kick", "Bass"], "ids": ["k", "b"], "start_beat": 32.0, "end_beat": 47.5, "levels_db": [-12.0, -13.4] },
        { "band": "low-mid", "tracks": ["Bass", "Pad"], "ids": ["b", "p"], "start_beat": 40.0, "end_beat": 44.0, "levels_db": [-22.5, -25.0] } ],
      "spectrum": {
        "edges_hz": [20, 60, 120, 250, 500, 1000, 2000, 4000, 8000, 16000, 20000],
        "bars": 0,
        "master": { "id": "master", "name": "Master", "bars_db": [],
          "db": [-18.5, -17.2, -22.0, -26.4, -28.1, -29.0, -27.5, -33.9, -38.2, -47.0],
          "side_db": [-8.4, -15.2, -18.0, -12.5, -9.8, -8.0, -7.5, -7.1, -6.8, -7.4] },
        "tracks": [
          { "id": "k", "name": "Kick", "bars_db": [], "db": [], "side_db": [],
            "share": [0.46, 0.58, 0.30, 0.10, 0.05, 0.06, 0.12, 0.10, 0.08, 0.05] },
          { "id": "b", "name": "Bass", "bars_db": [], "db": [], "side_db": [],
            "share": [0.52, 0.38, 0.45, 0.25, 0.10, 0.05, 0.02, 0.01, 0.0, 0.0] },
          { "id": "p", "name": "Pad", "bars_db": [], "db": [], "side_db": [],
            "share": [0.02, 0.03, 0.20, 0.45, 0.50, 0.39, 0.26, 0.29, 0.32, 0.35] },
          { "id": "l", "name": "Lead", "bars_db": [], "db": [], "side_db": [],
            "share": [0.0, 0.01, 0.05, 0.20, 0.35, 0.50, 0.60, 0.60, 0.60, 0.60] } ] }
    })json";

    const char* cleanReport = R"json({
      "sample_rate": 48000,
      "master": { "peak_db": -1.0, "clips": [] },
      "tracks": [
        { "id": "k", "name": "Kick", "peak_db": -4.0, "clips": [] },
        { "id": "b", "name": "Bass", "peak_db": -7.2, "clips": [] } ],
      "overlaps": []
    })json";

    // The low bands over time, made up: 32 bars at 120 BPM. The kick from
    // bar 9, a hit a beat; the bass from bar 9 on eighths, ducked under each
    // hit (a sidechain), out for bars 17-20; the pad a little low-mid. The
    // master is the tracks' powers summed.
    void addCurves (juce::var& report)
    {
        auto& spectrum = *report["spectrum"].getDynamicObject();
        const auto lines = spectrum.getProperty ("tracks");
        constexpr double hop = 0.025, secsPerBar = 2.0;
        constexpr int bars = 32;
        const auto points = (int) (bars * secsPerBar / hop);
        // Track, band, seconds: dB.
        auto level = [] (int track, int band, double t) -> double
        {
            const auto bar = (int) (t / secsPerBar);
            const auto sinceBeat = std::fmod (t, 0.5);
            const auto sinceEighth = std::fmod (t, 0.25);
            switch (track)
            {
                case 0: // kick: sub and low, falling fast
                    if (bar < 8) return -200.0;
                    return (band == 0 ? -10.0 : band == 1 ? -13.0 : -24.0) - 60.0 * sinceBeat;
                case 1: // bass: held, ducked for 120 ms after each kick
                {
                    if (bar < 8 || (bar >= 16 && bar < 20)) return -200.0;
                    const auto duck = bar >= 8 ? juce::jmax (0.0, 12.0 * (1.0 - sinceBeat / 0.12)) : 0.0;
                    return (band == 0 ? -15.0 : band == 1 ? -14.0 : -20.0) - duck - 8.0 * sinceEighth;
                }
                case 2: return band == 2 ? -30.0 : -60.0;
                default: return bar >= 16 && band == 2 ? -42.0 : -200.0;
            }
        };
        std::vector<std::vector<double>> sum (3, std::vector<double> ((size_t) points, 0.0));
        for (int i = 0; i < lines.size(); ++i)
        {
            juce::Array<juce::var> bands;
            for (int b = 0; b < 3; ++b)
            {
                juce::Array<juce::var> curve;
                for (int p = 0; p < points; ++p)
                {
                    const auto db = level (i, b, p * hop);
                    curve.add (std::round (db * 10.0) / 10.0);
                    sum[(size_t) b][(size_t) p] += std::pow (10.0, db / 10.0);
                }
                bands.add (curve);
            }
            lines[i].getDynamicObject()->setProperty ("low_db", bands);
        }
        juce::Array<juce::var> master;
        for (const auto& band : sum)
        {
            juce::Array<juce::var> curve;
            for (auto p : band)
                curve.add (p > 1e-20 ? std::round (100.0 * std::log10 (p)) / 10.0 : -200.0);
            master.add (curve);
        }
        spectrum.getProperty ("master").getDynamicObject()->setProperty ("low_db", master);
        juce::Array<juce::var> barSecs;
        for (int b = 0; b <= bars; ++b)
            barSecs.add (b * secsPerBar);
        spectrum.setProperty ("bar_secs", barSecs);
        spectrum.setProperty ("curve_hop_secs", hop);
        spectrum.setProperty ("bars", bars);
    }

    std::unique_ptr<juce::Component> view (const char* report, const juce::StringArray& skipped,
                                           const juce::String& status, bool error = false,
                                           int width = 680, int height = 880)
    {
        auto v = std::make_unique<MixCheckView>();
        if (report != nullptr)
        {
            auto parsed = juce::JSON::parse (report);
            if (parsed["spectrum"].isObject())
                addCurves (parsed);
            v->show (parsed, skipped);
        }
        v->setStatus (status, error);
        v->setSize (width, height);
        return v;
    }

    constexpr int phoneWidth = 375, phoneHeight = 620;   // a tab's, on the narrowest iPhone there is a build for
}

CARVE_STORY ("Windows", "MixCheck")
{
    story.add ("Problems", []
    {
        return view (reportWithProblems, { "Singer: external plugin (not carried yet)" },
                     TRANS ("Analysed in <seconds> s (prepared in <prepare> s)").replace ("<seconds>", "0.42").replace ("<prepare>", "0.08"));
    });
    // As after a click on the Kick / Bass overlap: two bars of the sub, the
    // kick's hits and the bass ducking under each.
    story.add ("Zoomed", []
    {
        auto v = view (reportWithProblems, {}, TRANS ("Analysed in <seconds> s (prepared in <prepare> s)").replace ("<seconds>", "0.42").replace ("<prepare>", "0.08"));
        if (auto* mix = dynamic_cast<MixCheckView*> (v.get()))
            mix->focusTimeline (0, 32.0, 36.0);
        return v;
    });
    story.add ("Phone", []
    {
        return view (reportWithProblems, { "Singer: external plugin (not carried yet)" },
                     TRANS ("Analysed in <seconds> s (prepared in <prepare> s)").replace ("<seconds>", "0.42").replace ("<prepare>", "0.08"),
                     false, phoneWidth, phoneHeight);
    });
    story.add ("Clean", [] { return view (cleanReport, {}, TRANS ("Analysing...")); });
    story.add ("Error", []
    {
        return view (nullptr, {}, TRANS ("Could not analyse the song: <error>").replace ("<error>", "song too long"), true);
    });
}
