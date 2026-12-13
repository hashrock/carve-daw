#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EffectPreviewFeed.h"
#include "../plugins/EffectPreview.h"

// The pictures an effect's window draws from its look-ahead preview
// (EffectPreviewSource): what the effect would do to the next few seconds of
// the song from the playhead, worked out without listening. Which effect
// draws which is its type's row (plugins::EffectDescriptor::preview).
namespace carve::app
{

// The effect's settings now, in the order of its kernel's table: what a
// preview runs it with.
using PreviewParameters = std::function<std::vector<float>()>;

//==============================================================================
// A dynamics effect over the half bar holding the playhead
// (plugins::dynamicsWindowAt), close enough to see one kick's transient and
// the attack biting into it: the input's level (filled), the output's (a
// line), and the gain reduction hanging from the top, each a pixel's peak
// over millisecond steps. A track shown beside it is a thin line of its own;
// when it is the compressor's sidechain source, it is also what the
// compressor hears.
class DynamicsPreviewGraph : public juce::Component,
                             private juce::Timer,
                             private juce::ChangeListener
{
public:
    DynamicsPreviewGraph (PreviewParameters, std::shared_ptr<EffectPreviewFeed>,
                          std::unique_ptr<plugins::EffectPreviewer>);
    ~DynamicsPreviewGraph() override;

    // The plot, the beats under it, and a row for the legend below those,
    // where it covers nothing.
    static constexpr int preferredHeight = 186;

    void paint (juce::Graphics&) override;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { recompute(); }
    void recompute();

    juce::Rectangle<float> plotArea() const;
    float levelToY (float db) const;
    float reductionToY (float db) const;
    float timeToX (double seconds) const;

    // The most of `values` over the steps in song seconds [from, to): a
    // pixel's peak. Nothing when no step falls there.
    std::optional<float> peakOver (const std::vector<float>& values, double from, double to) const;

    PreviewParameters parameters;
    std::shared_ptr<EffectPreviewFeed> source;
    std::unique_ptr<plugins::EffectPreviewer> previewer;

    // What is drawn, and what it was worked out from.
    plugins::DynamicsPreview shown;
    std::vector<float> overlayDb;
    std::vector<float> shownWith;
    int shownGeneration = -1;
    plugins::DynamicsWindow window;
    bool hasWindow = false;
    juce::String shownOverlay;
    double playhead = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamicsPreviewGraph)
};

//==============================================================================
// The spectra an EQ is shown over: what it hears in the seconds after the
// playhead, what comes out, and a track beside it -- the kick under the
// bass's EQ, say, to see where the two share the low end.
class SpectrumPreview
{
public:
    SpectrumPreview (std::shared_ptr<EffectPreviewFeed>, std::unique_ptr<plugins::EffectPreviewer>);

    static constexpr double seconds = 4.0;
    static constexpr int numBins = 2048;

    // Works them out again if the settings, the render or the playhead have
    // moved on. True when they changed.
    bool update (std::span<const float> parameters);

    // Draws the three over `area`, frequency along it through `hzToX`, with
    // a key to them in its top right corner (the top left is where an EQ
    // spells out the band under the pointer).
    void paint (juce::Graphics&, juce::Rectangle<float> area, const std::function<float (float)>& hzToX) const;

    // The frequencies along the bottom of `area`, in the 16 pixels under it.
    static void paintFrequencyLabels (juce::Graphics&, juce::Rectangle<float> area,
                                      const std::function<float (float)>& hzToX);

private:
    std::shared_ptr<EffectPreviewFeed> source;
    std::unique_ptr<plugins::EffectPreviewer> previewer;

    std::vector<float> input, output, overlay;   // dB per bin
    double binHz = 0.0;
    std::vector<float> shownWith;
    int shownGeneration = -1;
    double shownFrom = -1.0;
};

//==============================================================================
// A preview's picture under a strip that says what it shows: the track to
// show beside it, and whether it is rendering.
class PreviewedGraph : public juce::Component,
                       private juce::ChangeListener
{
public:
    PreviewedGraph (std::unique_ptr<juce::Component> graph, std::shared_ptr<EffectPreviewFeed>);
    ~PreviewedGraph() override;

    static constexpr int headerHeight = 26;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { refresh(); }
    void refresh();

    std::unique_ptr<juce::Component> graph;
    std::shared_ptr<EffectPreviewFeed> source;
    juce::Label overlayLabel;
    juce::ComboBox overlay;
    juce::Label status;
    std::vector<juce::String> overlayIds;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewedGraph)
};

} // namespace carve::app
