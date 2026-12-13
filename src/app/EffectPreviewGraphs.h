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
// A preview's picture with more than one view (the EQ's spectrum or
// spectrogram): PreviewedGraph's
// header switches between them, and can keep the choice in the app's
// settings -- the user's preference, not the song's, so it is not undone and
// does not count as an edit. A view may be taller than another; the picture
// is given its height when it changes.
class PreviewModes
{
public:
    struct Mode
    {
        juce::String id;     // what the settings keep
        juce::String name;   // what the switch says (translated)
        int height = 0;      // the picture's, in this view
    };

    virtual ~PreviewModes() = default;
    virtual std::vector<Mode> getPreviewModes() const = 0;
    // The key the app keeps the choice under in its settings.
    virtual juce::String getPreviewModeSetting() const = 0;
    virtual int getPreviewMode() const = 0;
    virtual void setPreviewMode (int) = 0;
};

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
    plugins::BeatWindow window;
    bool hasWindow = false;
    juce::String shownOverlay;
    double playhead = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamicsPreviewGraph)
};

//==============================================================================
// What an EQ is shown over, in one of two views:
//
// - spectrum: what it hears a moment either side of the playhead, what comes
//   out, and a track beside it (the kick under the bass's EQ, say, to see
//   where the two share the low end), following the playhead as it plays --
//   an analyser that needs no listening and lags nothing;
// - spectrogram: the bar holding the playhead (plugins::beatWindowAt), time
//   down and frequency across on the EQ's own axis, so a streak sits under
//   the handle that would move it -- before the EQ, and after it under that.
class SpectrumPreview
{
public:
    SpectrumPreview (std::shared_ptr<EffectPreviewFeed>, std::unique_ptr<plugins::EffectPreviewer>);

    enum class Mode { spectrum, spectrogram };
    void setMode (Mode);
    Mode getMode() const  { return mode; }

    // The spectrum's stretch either side of the playhead: a few FFT frames,
    // short enough to follow the notes, long enough to resolve the low end.
    static constexpr double spectrumSeconds = 0.15;
    // How long the EQ runs before what is drawn, so its filters have settled.
    static constexpr double warmUpSeconds = 0.5;
    static constexpr int numBins = 2048;
    // The spectrogram's rows (frames across the bar) and each frame's
    // window: 128 ms at the preview's 32 kHz, so bins every 7.8 Hz and a
    // bass's notes stand apart in the low end, where an EQ is most often
    // moved; a hit blurs over about a 16th note at 120 BPM. Half that window
    // (2048) parted the beats more sharply but merged 55 Hz and 82 Hz.
    static constexpr int spectrogramFrames = 128;
    static constexpr int spectrogramWindow = 4096;
    // The spectrogram's two panels, with their gaps, below the EQ's plot.
    static constexpr int spectrogramPanelHeight = 84;
    static constexpr int spectrogramHeight = 2 * spectrogramPanelHeight + 14;

    // Works them out again if the settings, the render or the playhead have
    // moved on. True when they changed.
    bool update (std::span<const float> parameters);

    // The spectrum view over `area`, frequency along it through `hzToX`,
    // with a key to it in its top right corner (the top left is where an EQ
    // spells out the band under the pointer).
    void paint (juce::Graphics&, juce::Rectangle<float> area, const std::function<float (float)>& hzToX) const;

    // The spectrogram view's two panels, stacked in `area` (spectrogramHeight
    // tall), frequency across through `hzToX`, with the playhead's line.
    void paintSpectrogram (juce::Graphics&, juce::Rectangle<float> area, const std::function<float (float)>& hzToX) const;

    // The frequencies along the bottom of `area`, in the 16 pixels under it.
    static void paintFrequencyLabels (juce::Graphics&, juce::Rectangle<float> area,
                                      const std::function<float (float)>& hzToX);

private:
    bool updateSpectrum (const plugins::PreviewSignals&, const std::vector<float>& values);
    bool updateSpectrogram (const plugins::PreviewSignals&, const std::vector<float>& values);
    void clear();

    std::shared_ptr<EffectPreviewFeed> source;
    std::unique_ptr<plugins::EffectPreviewer> previewer;
    Mode mode = Mode::spectrum;

    std::vector<float> input, output, overlay;   // dB per bin
    double binHz = 0.0;
    std::vector<float> shownWith;
    int shownGeneration = -1;
    double shownFrom = -1.0;

    // The spectrogram, before and after; the window it covers and where the
    // playhead is in it.
    plugins::Spectrogram before, after;
    plugins::BeatWindow window;
    double playhead = 0.0;
    // Drawn once per change into images a pixel column per column of the
    // area they were drawn for.
    mutable juce::Image beforeImage, afterImage;
    mutable bool beforeStale = true, afterStale = true;
    mutable int imagesWidth = 0;
};

//==============================================================================
// A preview's picture under a strip that says what it shows: the track to
// show beside it, and whether it is rendering.
//
// A picture with more than one view (PreviewModes) gets a switch at the
// header's right. With `rememberMode`, the view chosen is kept in the app's
// settings (under the picture's key) and the next window opens in it.
class PreviewedGraph : public juce::Component,
                       private juce::ChangeListener
{
public:
    PreviewedGraph (std::unique_ptr<juce::Component> graph, std::shared_ptr<EffectPreviewFeed>,
                    bool rememberMode = false);
    ~PreviewedGraph() override;

    static constexpr int headerHeight = 26;

    // How tall it wants to be: the header and the picture in its view, or
    // `graphHeight` for a picture with a single one. Switching views sets
    // its height to this, and its parent follows.
    int getPreferredHeight (int graphHeight) const;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { refresh(); }
    void refresh();
    void choose (int mode);

    std::unique_ptr<juce::Component> graph;
    PreviewModes* modes = nullptr;   // the graph's, if it has views
    juce::String modeSetting;        // where the view is kept; empty: not kept
    juce::OwnedArray<juce::TextButton> modeButtons;
    std::shared_ptr<EffectPreviewFeed> source;
    juce::Label overlayLabel;
    juce::ComboBox overlay;
    juce::Label status;
    std::vector<juce::String> overlayIds;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewedGraph)
};

} // namespace carve::app
