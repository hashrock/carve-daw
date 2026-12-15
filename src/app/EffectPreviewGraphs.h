#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EffectPreviewFeed.h"
#include "EffectWindowLayout.h"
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
// spectrogram, a dynamics effect's graph or its detail): PreviewedGraph's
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
// One of a dynamics effect's settings, as its preview lets the user drag it:
// read and written in the picture's own unit (dB for a threshold,
// milliseconds for a time), through the same gestures a knob makes, so a drag
// undoes, automates and marks the song edited as a knob's turn does. Built
// by the window's owner from the effect's parameters (createEffectGraph); an
// empty `value` means the effect has no such setting.
struct PreviewHandle
{
    std::function<float()> value;
    std::function<void (float)> setValue;   // within [minimum, maximum]
    std::function<void()> beginGesture, endGesture;
    std::function<std::optional<float>()> defaultValue;
    std::function<juce::String()> valueText;   // the parameter's own, with its unit
    float minimum = 0.0f, maximum = 1.0f;

    explicit operator bool() const  { return value != nullptr && setValue != nullptr; }
};

struct DynamicsHandles
{
    PreviewHandle threshold, attack, release;

    // False once the effect has left the song: nothing above is called then.
    std::function<bool()> isAvailable;
};

//==============================================================================
// A dynamics effect over the half bar holding the playhead
// (plugins::dynamicsWindowAt), close enough to see one kick's transient and
// the attack biting into it: the input's level (filled), the output's (a
// line), and the gain reduction hanging from the top, each a pixel's peak
// over millisecond steps. A track shown beside it is a thin line of its own;
// when it is the compressor's sidechain source, it is also what the
// compressor hears.
//
// Its detail view (carve-lab's dynamics panel, brought over): the level
// before the effect and after it, and the difference -- what the effect did
// -- under them, each smoothed over a few milliseconds, over what they were
// before the last knob move (or what the Pin button holds). The wheel zooms
// it, from a few milliseconds to all that is rendered, and a drag scrolls;
// a double-click goes back to the half bar at the playhead.
//
// The level axis zooms too, in either view: with the buttons in the plot's
// corner (all a touch screen has, as JUCE passes on no pinch there), the
// wheel or a pinch in the graph, and the wheel with Cmd in the detail. Zoomed
// in, a drag on the plot scrolls it, and a double-click shows it all again.
//
// With handles (setHandles), the graph view is also where the threshold and
// the times are set: the threshold a line across the level axis, dragged up
// and down; the attack a span from where the deepest gain reduction in the
// window starts to swing in, and the release one from where it is deepest,
// each with a handle at its end dragged sideways. A double-click on one puts
// it back to its default.
class DynamicsPreviewGraph : public juce::Component,
                             public PreviewModes,
                             private juce::Timer,
                             private juce::ChangeListener
{
public:
    DynamicsPreviewGraph (PreviewParameters, std::shared_ptr<EffectPreviewFeed>,
                          std::unique_ptr<plugins::EffectPreviewer>);
    ~DynamicsPreviewGraph() override;

    // The plot, the beats under it, and a row for the legend below those,
    // where it covers nothing; the detail view's two plots, likewise.
    static constexpr int preferredHeight = 250;
    static constexpr int detailHeight = 340;

    // PreviewModes: the graph, or the detail.
    std::vector<Mode> getPreviewModes() const override;
    juce::String getPreviewModeSetting() const override  { return "dynamicsPreviewMode"; }
    int getPreviewMode() const override  { return detailed ? 1 : 0; }
    void setPreviewMode (int) override;

    // What the detail view compares with: these settings, held until
    // unpinned; or, unpinned, the settings before the last knob move.
    void pin (bool);
    // The detail view's stretch, song seconds; it then stays there.
    void showDetail (double fromSeconds, double toSeconds);

    // Zooms the level axis about the threshold, or the top without one in
    // view; below 1 is closer.
    void zoomLevels (float factor);

    // The settings the graph view lets the user drag.
    void setHandles (DynamicsHandles);

    // Which handle is under the pointer: for the playground's pictures of
    // one held.
    enum class Grab { none, threshold, attack, release };
    void showHover (Grab g)  { hovered = g; repaint(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scale) override;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { recompute(); }
    void recompute();
    void recomputeDetail (const std::shared_ptr<const plugins::PreviewSignals>&, int generation,
                          const juce::String& overlay, const std::vector<float>& values);
    void noteKnobs (const std::vector<float>& values);
    void paintDetail (juce::Graphics&);
    void zoomAround (float x, double factor);
    void zoomLevelsAround (float db, float factor);
    void updateZoomButtons();

    juce::Rectangle<float> plotArea() const;
    // Where the levels are drawn: all of the plot, or the detail's upper one.
    juce::Rectangle<float> levelsArea() const;
    // On the part of the axis shown; past it, levelToY goes outside the plot.
    float levelToY (float db) const;
    float yToLevel (float y) const;
    void paintLevelGrid (juce::Graphics&) const;
    float reductionToY (float db) const;
    float timeToX (double seconds) const;

    // The most of `values` over the steps in song seconds [from, to): a
    // pixel's peak. Nothing when no step falls there.
    std::optional<float> peakOver (const std::vector<float>& values, double from, double to) const;

    // The handles: whether there are any to use now, the one a handle is,
    // where each is drawn, and which is at a point.
    bool handlesUsable() const;
    PreviewHandle* handleFor (Grab);
    float thresholdY() const;
    // Song seconds the attack and the release are measured from: where the
    // window's deepest gain reduction starts to swing in, and where it is
    // deepest.
    std::pair<double, double> timeAnchors() const;
    std::optional<juce::Point<float>> timeHandlePosition (Grab) const;
    Grab grabAt (juce::Point<float>) const;
    void paintHandles (juce::Graphics&);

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

    // The detail view: per step, levels smoothed over a few milliseconds
    // (dB), after the effect now and with the settings compared against.
    struct Detail
    {
        double startSeconds = 0.0, stepSeconds = 0.0;
        std::vector<float> input, output, compared, overlay;
        double endSeconds() const  { return startSeconds + stepSeconds * (double) input.size(); }
    };
    bool detailed = false;
    Detail detail;
    std::vector<float> detailWith, comparedWith;
    int detailGeneration = -1;
    juce::String detailOverlay;

    // What it compares with, and how the knobs have moved.
    std::vector<float> compareTo, lastValues;
    bool pinned = false;
    std::uint32_t lastMoveMs = 0;

    // The detail view's stretch, when the user has zoomed or scrolled it
    // (else it is the half bar at the playhead).
    bool viewHeld = false;
    double viewFrom = 0.0, viewTo = 0.0;
    float dragFromX = 0.0f, dragFromY = 0.0f;
    double dragViewFrom = 0.0;
    juce::TextButton pinButton;

    LevelRange levels;
    float dragLevelsLow = 0.0f;
    juce::TextButton zoomOutButton, zoomInButton;

    DynamicsHandles handles;
    Grab hovered = Grab::none, dragged = Grab::none;
    float dragStartValue = 0.0f;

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
//   the handle that would move it, as it comes out of the EQ, with the
//   track beside it over it in a colour of its own.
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
    // The spectrogram with the gap over it, below the EQ's plot.
    static constexpr int spectrogramHeight = 216;

    // Works them out again if the settings, the render or the playhead have
    // moved on. True when they changed.
    bool update (std::span<const float> parameters);

    // The spectrum view over `area`, frequency along it through `hzToX`,
    // with a key to it in its top right corner (the top left is where an EQ
    // spells out the band under the pointer).
    void paint (juce::Graphics&, juce::Rectangle<float> area, const std::function<float (float)>& hzToX) const;

    // The spectrogram view, filling `area`, frequency across through `hzToX`,
    // with the playhead's line.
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

    // The spectrogram of what comes out, and of the track beside it (empty
    // without one); the window they cover and where the playhead is in it.
    plugins::Spectrogram after, beside;
    plugins::BeatWindow window;
    double playhead = 0.0;
    // Drawn once per change into images a pixel column per column of the
    // area they were drawn for.
    mutable juce::Image afterImage, besideImage;
    mutable bool afterStale = true, besideStale = true;
    mutable int imageWidth = 0;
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
