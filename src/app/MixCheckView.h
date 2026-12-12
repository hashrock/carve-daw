#pragma once

// What Mix Check (MixCheckWindow.h) shows: carve-core's mix analysis report
// (its analysis.rs, as JSON): a chart of the master's tonal balance with the
// tracks that make up each band, then rows -- every track's peak, where each
// clips, who owns the low end, which tracks share a low band -- under a
// status line. Under the chart, the low bands' levels over time as curves,
// the master's and each track's, to zoom into. Apart
// from the analysis that makes the report, so it can be drawn without one.

#include <functional>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

class MixCheckView : public juce::Component,
                     private juce::ListBoxModel
{
public:
    MixCheckView();

    // A report as carve-core writes it, and what the analysis left out.
    void show (const juce::var& report, const juce::StringArray& skipped);
    void setStatus (const juce::String& text, bool isError);

    // The low-end curves on one band (0 sub, 1 low, 2 low-mid) between two
    // beats, a little either side: what a click on an overlap row does.
    void focusTimeline (int band, double startBeat, double endBeat);

    // A row with a place in the song was clicked: its beat.
    std::function<void (double)> onSeek;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scale) override;

private:
    struct Row
    {
        enum class Kind { heading, peak, clipping, overlap, note } kind = Kind::note;
        juce::String text, detail;
        std::optional<double> beat;   // where a click takes the playhead
        bool warn = false;
        int band = -1;                // an overlap's low band
        double endBeat = 0.0;         // an overlap's end
    };

    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

    void paintTonal (juce::Graphics&, juce::Rectangle<int> area) const;
    void paintTimeline (juce::Graphics&, juce::Rectangle<int> area) const;
    juce::Rectangle<int> tonalArea() const;      // the chart and the timeline
    juce::Rectangle<int> chartArea() const;
    juce::Rectangle<int> timelineArea() const;
    juce::Rectangle<int> timelinePlot() const;   // the curves, in the timeline
    std::vector<juce::Rectangle<int>> bandTabs() const;   // sub, low, low-mid
    double timeAt (float x) const;
    double beatToSeconds (double beat) const;
    void zoomAround (float x, double factor);
    std::vector<juce::Rectangle<int>> keyRects() const;   // per track; empty where it did not fit

    // The report's spectrum (carve-core's spectrum.rs), as the chart needs it.
    struct Tonal
    {
        std::vector<double> edges;                 // Hz, one more than the bands
        std::vector<double> master;                // dB per octave, per band
        juce::StringArray tracks;
        std::vector<std::vector<double>> shares;   // per track, per band, 0..1
        // The low bands' levels over time (dB, a point every curveHop
        // seconds), per band: the master's, then per track.
        std::vector<std::vector<float>> masterLow;
        std::vector<std::vector<std::vector<float>>> trackLow;
        double curveHop = 0.025;
        std::vector<double> barSecs;   // each bar's start, then the song's end
    };
    std::optional<Tonal> tonal;
    int timelineTrack = -1;   // the track drawn on top in the curves; -1 for none
    int timelineBand = 0;     // which low band the curves show
    double viewStart = 0.0, viewEnd = 0.0;   // seconds; equal for the whole song
    std::optional<juce::Point<float>> dragFrom;
    double dragViewStart = 0.0;
    bool dragged = false;

    juce::String status;
    bool statusIsError = false;
    std::vector<Row> rows;
    juce::ListBox list;
};

} // namespace carve::app
