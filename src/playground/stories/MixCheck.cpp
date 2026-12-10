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

    // The spectrum's bar-by-bar levels, made up: 32 bars, the pad from the
    // start, kick and bass at the drop (bar 9, the bass out for bars 17-20),
    // the lead from bar 17. The master is the tracks' powers summed.
    void addBars (juce::var& report)
    {
        auto& spectrum = *report["spectrum"].getDynamicObject();
        const auto masterDb = spectrum.getProperty ("master")["db"];
        const auto lines = spectrum.getProperty ("tracks");
        const auto bands = masterDb.size();
        const int bars = 32;
        auto playing = [] (int track, int bar)
        {
            switch (track)
            {
                case 0:  return bar >= 8;
                case 1:  return bar >= 8 && (bar < 16 || bar >= 20);
                case 2:  return true;
                default: return bar >= 16;
            }
        };
        std::vector<std::vector<double>> sum ((size_t) bars, std::vector<double> ((size_t) bands, 0.0));
        for (int i = 0; i < lines.size(); ++i)
        {
            juce::Array<juce::var> rows;
            for (int bar = 0; bar < bars; ++bar)
            {
                juce::Array<juce::var> row;
                for (int b = 0; b < bands; ++b)
                {
                    const auto share = (double) lines[i]["share"][b];
                    // A little movement bar to bar: the fourth bar of a phrase busier.
                    const auto db = playing (i, bar) && share > 0.0
                                      ? (double) masterDb[b] + 10.0 * std::log10 (share) + (bar % 4 == 3 ? 2.0 : 0.0)
                                      : -200.0;
                    row.add (db);
                    sum[(size_t) bar][(size_t) b] += std::pow (10.0, db / 10.0);
                }
                rows.add (row);
            }
            lines[i].getDynamicObject()->setProperty ("bars_db", rows);
        }
        juce::Array<juce::var> masterRows;
        for (const auto& row : sum)
        {
            juce::Array<juce::var> r;
            for (auto p : row)
                r.add (p > 1e-20 ? 10.0 * std::log10 (p) : -200.0);
            masterRows.add (r);
        }
        spectrum.getProperty ("master").getDynamicObject()->setProperty ("bars_db", masterRows);
        spectrum.setProperty ("bars", bars);
    }

    std::unique_ptr<juce::Component> view (const char* report, const juce::StringArray& skipped,
                                           const juce::String& status, bool error = false)
    {
        auto v = std::make_unique<MixCheckView>();
        if (report != nullptr)
        {
            auto parsed = juce::JSON::parse (report);
            if (parsed["spectrum"].isObject())
                addBars (parsed);
            v->show (parsed, skipped);
        }
        v->setStatus (status, error);
        v->setSize (680, 880);
        return v;
    }
}

CARVE_STORY ("Windows", "MixCheck")
{
    story.add ("Problems", []
    {
        return view (reportWithProblems, { "Singer: external plugin (not carried yet)" },
                     TRANS ("Analysed in <seconds> s (prepared in <prepare> s)").replace ("<seconds>", "0.42").replace ("<prepare>", "0.08"));
    });
    story.add ("Clean", [] { return view (cleanReport, {}, TRANS ("Analysing...")); });
    story.add ("Error", []
    {
        return view (nullptr, {}, TRANS ("Could not analyse the song: <error>").replace ("<error>", "song too long"), true);
    });
}
