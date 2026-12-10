#pragma once

// What Mix Check (MixCheckWindow.h) shows: carve-core's mix analysis report
// (its analysis.rs, as JSON) laid out as rows -- every track's peak, where
// each clips, which tracks share a low band -- under a status line. Apart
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

    // A row with a place in the song was clicked: its beat.
    std::function<void (double)> onSeek;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row
    {
        enum class Kind { heading, peak, clipping, overlap, note } kind = Kind::note;
        juce::String text, detail;
        std::optional<double> beat;   // where a click takes the playhead
        bool warn = false;
    };

    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;

    juce::String status;
    bool statusIsError = false;
    std::vector<Row> rows;
    juce::ListBox list;
};

} // namespace carve::app
