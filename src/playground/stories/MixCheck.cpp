// Mix Check's report (MixCheckView): carve-core's analysis JSON, here written
// by hand in its shape (carve-core's analysis.rs), at the window's size.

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
        { "band": "low-mid", "tracks": ["Bass", "Pad"], "ids": ["b", "p"], "start_beat": 40.0, "end_beat": 44.0, "levels_db": [-22.5, -25.0] } ]
    })json";

    const char* cleanReport = R"json({
      "sample_rate": 48000,
      "master": { "peak_db": -1.0, "clips": [] },
      "tracks": [
        { "id": "k", "name": "Kick", "peak_db": -4.0, "clips": [] },
        { "id": "b", "name": "Bass", "peak_db": -7.2, "clips": [] } ],
      "overlaps": []
    })json";

    std::unique_ptr<juce::Component> view (const char* report, const juce::StringArray& skipped,
                                           const juce::String& status, bool error = false)
    {
        auto v = std::make_unique<MixCheckView>();
        if (report != nullptr)
            v->show (juce::JSON::parse (report), skipped);
        v->setStatus (status, error);
        v->setSize (620, 520);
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
