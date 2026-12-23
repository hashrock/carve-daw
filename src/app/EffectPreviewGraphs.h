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

#include "TouchMetrics.h"
#include "EffectPreviewFeed.h"
#include "EffectWindowLayout.h"
#include "../plugins/EffectPreview.h"

// Foresight: the pictures an effect's window draws from its preview of the
// song ahead (EffectPreviewSource): what the effect would do to the next few seconds of
// the song from the playhead, worked out without listening. Which effect
// draws which is its type's row (plugins::EffectDescriptor::preview).
namespace carve::app
{

// The effect's settings now, in the order of its kernel's table: what a
// preview runs it with.
using PreviewParameters = std::function<std::vector<float>()>;

//==============================================================================
// One of an effect's settings, as its preview lets the user drag it: read and
// written in the picture's own unit (dB for a threshold or a band's gain,
// milliseconds for a time, Hz), through the same gestures a knob makes, so a drag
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

    // What the detector adds to what it hears, in dB, for a type with a knob
    // for that: the sidechain is drawn that much up, where the threshold
    // meets it.
    std::function<float()> detectorGainDb;
};

// One band of a multiband effect, as a picture of its own: what its button
// says, which band it is (plugins::EffectPreviewer::listenTo), what is
// dragged on it, and whether its detector hears the sidechain now.
struct DynamicsBand
{
    juce::String name;
    int band = 0;
    DynamicsHandles handles;
    std::function<bool()> hearsSidechain;
};

//==============================================================================
// A dynamics effect over the half bar holding the playhead
// (plugins::dynamicsWindowAt), close enough to see one kick's transient and
// the attack biting into it: the input's level (filled), the output's (a
// line), and the gain reduction hanging from the top, each a pixel's peak
// over millisecond steps. A track shown beside it is a thin line of its own.
// On a sidechain, what the detector hears is always there too, at the level
// it compares with the threshold: that, not the input, is what the line is
// set against, whatever track is shown beside.
//
// The level axis zooms: with the buttons in the plot's corner (all a touch
// screen has, as JUCE passes on no pinch there), the wheel or a pinch. Zoomed
// in, a drag on the plot scrolls it, and a double-click shows it all again.
//
// A multiband effect is shown a band at a time (setBands), picked with the
// buttons over the plot: that band as it comes in and as it goes out, and what
// is taken off it. All of the sound in one picture would say how loud the
// lows are and little about the rest.
//
// With handles (setHandles), it is also where the threshold and
// the times are set: the threshold a line across the level axis, dragged up
// and down; the attack a span from where the deepest gain reduction in the
// window starts to swing in, and the release one from where it is deepest,
// each with a handle at its end dragged sideways. A double-click on one puts
// it back to its default.
class DynamicsPreviewGraph : public juce::Component,
                             private juce::Timer,
                             private juce::ChangeListener
{
public:
    DynamicsPreviewGraph (PreviewParameters, std::shared_ptr<EffectPreviewFeed>,
                          std::unique_ptr<plugins::EffectPreviewer>);
    ~DynamicsPreviewGraph() override;

    // The plot, and the beats under it.
    static constexpr int preferredHeight = 330;

    // Zooms the level axis about the threshold, or the top without one in
    // view; below 1 is closer.
    void zoomLevels (float factor);

    // The settings it lets the user drag.
    void setHandles (DynamicsHandles);

    // For an effect with bands, in place of setHandles: the pictures to pick
    // from, the first one picked.
    void setBands (std::vector<DynamicsBand>);
    void showBand (int index);

    // Not while nobody can see it: then nothing here runs the effect, however
    // its knobs or the playhead move. Back, it catches up at once.
    void setWorking (bool);

    // The bands' buttons over the plot, besides preferredHeight.
    static constexpr int bandRowHeight = isTouchUi ? 40 : 28;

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
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (isTimerRunning())
            recompute();
    }
    void recompute();
    void zoomLevelsAround (float db, float factor);
    void updateZoomButtons();

    juce::Rectangle<float> plotArea() const;
    // On the part of the axis shown; past it, levelToY goes outside the plot.
    float levelToY (float db) const;
    float yToLevel (float y) const;
    void paintLevelGrid (juce::Graphics&) const;
    void paintReduction (juce::Graphics&) const;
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
    std::vector<float> overlayDb, sidechainDb;
    std::vector<float> shownWith;
    int shownGeneration = -1;
    plugins::BeatWindow window;
    bool hasWindow = false;
    double playhead = 0.0;

    float dragFromX = 0.0f, dragFromY = 0.0f;

    LevelRange levels;
    float dragLevelsLow = 0.0f;
    juce::TextButton zoomOutButton, zoomInButton;

    std::vector<DynamicsBand> bands;
    std::vector<std::unique_ptr<juce::TextButton>> bandButtons;
    int shownBand = 0;

    DynamicsHandles handles;
    Grab hovered = Grab::none, dragged = Grab::none;
    float dragStartValue = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamicsPreviewGraph)
};

//==============================================================================
// What comes out of an EQ over the bar holding the playhead
// (plugins::beatWindowAt): time down and frequency across on the EQ's own
// axis, so a streak sits under the handle that would move it, with a track
// beside it (the kick under the bass's EQ, say, to see where the two share
// the low end) over it in a colour of its own.
class SpectrogramPreview
{
public:
    SpectrogramPreview (std::shared_ptr<EffectPreviewFeed>, std::unique_ptr<plugins::EffectPreviewer>);

    // How long the EQ runs before what is drawn, so its filters have settled.
    // With a sidechain, also so a ducking band has heard how loud it gets.
    static constexpr double warmUpSeconds = 0.5, sidechainWarmUpSeconds = 2.0;
    static constexpr int numBins = 2048;
    // The rows (frames across the bar) and each frame's window: 128 ms at
    // the preview's 32 kHz, so bins every 7.8 Hz and a bass's notes stand
    // apart in the low end, where an EQ is most often moved; a hit blurs
    // over about a 16th note at 120 BPM. Half that window (2048) parted the
    // beats more sharply but merged 55 Hz and 82 Hz.
    static constexpr int spectrogramFrames = 128;
    static constexpr int spectrogramWindow = 4096;

    // Works it out again if the settings, the render or the playhead's bar
    // have moved on.
    void update (std::span<const float> parameters);

    // Filling `panel`, frequency across through `hzToX`, with the playhead's
    // line.
    void paint (juce::Graphics&, juce::Rectangle<float> panel, const std::function<float (float)>& hzToX) const;

    // The frequencies along the bottom of `area`, in the 16 pixels under it.
    static void paintFrequencyLabels (juce::Graphics&, juce::Rectangle<float> area,
                                      const std::function<float (float)>& hzToX);

    // Where it and the track beside it are likely to clash is lit up
    // (plugins::ClashMap), in this colour: none the sounds themselves or a
    // band is drawn in.
    static const juce::Colour clashColour;

    // How much they clash between two frequencies over what is shown, 0 to 1:
    // the most at each moment, averaged.
    float clashBetween (double lowHz, double highHz) const;

    // How far a band of a ducking EQ is down, in dB, zero or more: at each
    // frame (spectrogramFrames, the first at the top), at the playhead, and
    // the deepest here.
    static constexpr int maxBands = 4;
    std::span<const float> duckingOf (int band) const;
    float duckingNow (int band) const;
    float deepestDucking (int band) const;

    // Whether there is a track for it to duck under.
    bool hasSidechain() const;

private:
    void clear();
    void paintClashes (juce::Graphics&, juce::Rectangle<float> panel, int width, const std::function<float (float)>& hzOf) const;

    std::shared_ptr<EffectPreviewFeed> source;
    std::unique_ptr<plugins::EffectPreviewer> previewer;

    double binHz = 0.0;
    std::vector<float> shownWith;
    int shownGeneration = -1;

    // What comes out, and the track beside it (empty without one); the
    // window they cover and where the playhead is in it.
    plugins::Spectrogram after, beside;
    plugins::ClashMap clashes;
    std::array<std::vector<float>, maxBands> ducking;
    plugins::BeatWindow window;
    double playhead = 0.0;
    // Drawn once per change into images a pixel column per column of the
    // area they were drawn for.
    mutable juce::Image afterImage, besideImage, clashImage;
    mutable bool afterStale = true, besideStale = true;
    mutable int imageWidth = 0;
};

//==============================================================================
// The Foresight badge: says the picture under it is of sound that has not
// played yet, and turns that picture on and off. It names the feature in
// every language, and what is being shown in its tooltip -- and, for a touch
// screen, which has none, in a call-out when it is held down (or right
// clicked), that a press anywhere else closes. Dim while there is nothing
// ahead to show, so it never claims a picture that is not there.
class ForesightBadge : public juce::Component,
                       public juce::SettableTooltipClient
{
public:
    explicit ForesightBadge (plugins::EffectPreviewKind);

    static constexpr const char* name = "Foresight";

    // On while the picture is there, and lit once there is sound ahead in it.
    void setOn (bool);
    bool isOn() const  { return on; }
    void setShowing (bool);
    int getPreferredWidth() const;

    // A press turns it over.
    std::function<void()> onPress;

    // Opens the call-out, on a right click or a press held. The words follow what the badge shows while it is
    // open: a render that ends under it turns the grey badge on.
    void explain();

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    class Explanation;

    const plugins::EffectPreviewKind kind;
    bool on = true;
    bool showing = false;
    bool pressed = false;
    juce::Component::SafePointer<Explanation> explanation;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ForesightBadge)
};

//==============================================================================
// A preview's picture under a strip that says what it shows: the track to
// show beside it, whether it is rendering, and the Foresight badge, which
// turns it on and off. Off, the strip is the badge alone, with the effect's
// own picture under it if it has one without what is ahead (an EQ's curve),
// and nothing is rendered. Nor is it while its window cannot be seen
// (followWindow).
class PreviewedGraph : public juce::Component,
                       private juce::ChangeListener,
                       private juce::Timer
{
public:
    PreviewedGraph (std::unique_ptr<juce::Component> graph, std::shared_ptr<EffectPreviewFeed>,
                    plugins::EffectPreviewKind);
    ~PreviewedGraph() override;

    static constexpr int headerHeight = 26;

    // How tall the picture is on and off; 0 for none. Tells the picture
    // itself, when it stays.
    void setHeights (int whenOn, int whenOff, std::function<void (bool)> tellPicture = nullptr);
    int getWantedHeight() const  { return headerHeight + (isOn() ? heightOn : heightOff); }

    bool isOn() const  { return badge.isOn(); }
    void setOn (bool);
    // The user turned it over: its height is another.
    std::function<void (bool)> onTurned;

    // Asked while off, whether to leave the track's picker there: it picks
    // more than what is drawn (what an EQ's bands duck under).
    std::function<bool()> needsTrack;

    // Whether its window can be seen (WindowSeen.h), asked from now on: while
    // it cannot, nothing is rendered or worked out, as while off. Without
    // one it counts as seen.
    void followWindow (std::function<bool()> isSeen);
    // Tells the picture when it need not work anything out, and when it does
    // again. Set before setOn.
    std::function<void (bool)> onWorking;

    // Opens the badge's call-out: for the playground's pictures of it.
    void explainBadge()  { badge.explain(); }

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { refresh(); }
    void timerCallback() override
    {
        showControls();
        updateWorking();
    }
    void updateWorking();
    void refresh();
    void showControls();

    const plugins::EffectPreviewKind kind;
    int heightOn = 0, heightOff = 0;
    std::function<void (bool)> pictureFollows;
    std::function<bool()> windowSeen;
    std::optional<bool> working;   // as last told; empty before the first
    std::unique_ptr<juce::Component> graph;
    std::shared_ptr<EffectPreviewFeed> source;
    juce::Label overlayLabel;
    juce::ComboBox overlay;
    juce::Label status;
    ForesightBadge badge;
    std::vector<juce::String> overlayIds;

    // The app has no tooltip window of its own (see ClipPropertiesPanel):
    // one for what is in here.
    class OwnTooltips : public juce::TooltipWindow
    {
    public:
        explicit OwnTooltips (juce::Component& ownerToServe) : juce::TooltipWindow (nullptr, 400), owner (ownerToServe) {}

        juce::String getTipFor (juce::Component& c) override
        {
            return owner.isParentOf (&c) ? juce::TooltipWindow::getTipFor (c) : juce::String();
        }

    private:
        juce::Component& owner;
    };

    OwnTooltips tooltips { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreviewedGraph)
};

} // namespace carve::app
