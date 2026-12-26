#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "AppFiles.h"
#include "FileChooser.h"
#include "Fonts.h"
#include "KnobPanel.h"
#include "InstrumentEditorBase.h"
#include "PresetManager.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

namespace gabber = plugins::gabber;

// The Gabber Kick's panel, top to bottom in signal order: the source, its
// drive stages, the output. The sound is mostly in the shapes of things, so
// the shapes are what is edited -- pitch fall, loudness, each stage's EQ sweep
// and transfer curve are graphs with handles to drag, and knobs are left for
// the values that have no shape.
//
// Everything reads the patch from the plugin when it paints and writes it
// back whole on an edit, so a preset or an undo needs no path of its own into
// the panel. The drive stages share one panel under a row of tabs, so a long
// chain costs a tab rather than a screen; the panel is addressed by index in
// the chain, and picking a tab just points it somewhere else.
class GabberKickEditor : public InstrumentEditorBase<plugins::GabberKickTarget>
{
public:
    // The window opens at the default and can be pulled larger; the graphs
    // take up whatever it is given. Below the minimum, the viewport scrolls.
    static constexpr int defaultWidth = 860, minWidth = 720;
    static int getMinHeight()  { return minHeight; }

    // Narrower than minWidth (a phone) the graphs of a panel stack, with
    // their knobs under them.
    int getMinHeightFor (int width) const;

    // Unlike the other editors it fills the window it is given, from the
    // default size up.
    juce::Point<int> getPreferredSize() const override  { return { defaultWidth, getMinHeight() }; }

    void fitTo (juce::Rectangle<int> area, int scrollBarThickness) override;

    explicit GabberKickEditor (plugins::PluginRef);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    using Patch = gabber::Patch;
    using Stage = gabber::Stage;
    using Shape = gabber::Shape;

    static constexpr juce::uint32 panelColour = 0xff2a2a31, dimText = 0xffb8b8c0,
                                  endColour = 0xff9a86f0,
                                  gridColour = 0xff3a3a44, plotColour = 0xff1d1d22;

    static constexpr int margin = 6, gap = 6, rowHeight = 24, titleHeight = 14,
                         sourceHeight = 150, stageHeight = 176, tabHeight = 26, stagesLabelHeight = 20, outputHeight = 116,
                         sourceKnobsWidth = 170, foldedGraphHeight = 124, foldedRowHeight = 28;

    static bool isFoldedAt (int width)  { return width < minWidth; }
    int getFoldedSourceHeight (int width) const;
    int getFoldedOutputHeight() const;
    void layOutFolded (juce::Rectangle<int> area);

    static constexpr int minHeight = PresetBar::height + margin * 2 + rowHeight + gap + sourceHeight + gap
                                     + stagesLabelHeight + tabHeight + stageHeight + gap + outputHeight;

    //==========================================================================
    // A plot with draggable handles. Both axes run 0..1 in plot space, y down;
    // what that means in Hz or seconds is up to whoever fills it in.
    class Graph : public juce::Component
    {
    public:
        struct Curve   { std::function<double (double)> y; juce::Colour colour; };
        struct Handle  { double x, y; juce::Colour colour; juce::String label; };

        std::function<std::vector<Curve>()> getCurves;
        std::function<std::vector<Handle>()> getHandles;
        std::function<void (int, double, double)> onDrag;
        juce::StringArray axis;
        juce::String title;
        bool showDiagonal = false;

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

        void mouseDrag (const juce::MouseEvent& e) override;

        void mouseUp (const juce::MouseEvent&) override  { active = -1; }

    private:
        static constexpr int headerHeight = 13, axisHeight = 12;

        juce::Rectangle<float> getPlot() const;

        juce::Point<float> toScreen (double x, double y) const;

        int active = -1;
    };

    //==========================================================================
    // A knob over one number in the patch, live as it turns: re-rendering a
    // kick is cheap, and hearing the change while dragging is the point.
    class PatchKnob : public Knob
    {
    public:
        PatchKnob (const juce::String& knobName, double minimum, double maximum, double interval,
                   const juce::String& suffix, double defaultValue,
                   std::function<double()> getter, std::function<void (double)> setter);

        void refresh() override;

    protected:
        juce::String getValueText() override  { return dial.getTextFromValue (dial.getValue()); }

    private:
        std::function<double()> get;
        std::function<void (double)> set;
        bool isRefreshing = false;
    };

    std::unique_ptr<KnobSection> makeSection();

    //==========================================================================
    // One drive stage: EQ, then shaper.
    class StagePanel : public juce::Component
    {
    public:
        explicit StagePanel (GabberKickEditor& editorToUse);

        void setIndex (int newIndex)  { index = newIndex; refresh(); }

        void refresh();

        int getFoldedHeight (int width) const;

        void paint (juce::Graphics& g) override;

        void resized() override;

    private:
        Stage read() const;

        void change (std::function<void (Stage&)> apply);

        void swapWith (int other);

        static double toPlotX (double hz)  { return std::log (hz / 20.0) / std::log (900.0); }
        static double toHz (double x)      { return 20.0 * std::pow (900.0, x); }

        void buildEq();

        void buildShaper();

        GabberKickEditor& editor;
        int index = 0;
        juce::TextButton enabled { "On" }, up { "<" }, down { ">" }, duplicate { TRANS ("Duplicate") }, remove { TRANS ("Delete") };
        juce::ComboBox shape;
        Graph eq, curve;
        std::unique_ptr<KnobSection> eqKnobs, shaperKnobs;
        bool isRefreshing = false;
    };

    //==========================================================================
    // One tab per stage, in chain order, and a + at the end. A bypassed
    // stage's tab is dimmed, so the chain can be read without visiting it.
    class StageTabs : public juce::Component,
                      public juce::SettableTooltipClient
    {
    public:
        explicit StageTabs (GabberKickEditor& editorToUse);

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

        void mouseDrag (const juce::MouseEvent& e) override;

        void mouseUp (const juce::MouseEvent&) override;

    private:
        static constexpr int none = -2, plus = -1, tabGap = 3, plusWidth = 32, maxTabWidth = 84,
                             minWidthForWord = 62, dragThreshold = 4;

        int getTabWidth (int count) const;

        juce::Rectangle<int> getTabArea (int i, int tabWidth) const;

        int tabAt (int x, int count) const;

        GabberKickEditor& editor;
        int dragged = none, grabOffset = 0, dragX = 0;
        bool dragActive = false;
    };

    //==========================================================================
    class Waveform : public juce::Component
    {
    public:
        explicit Waveform (GabberKickEditor& editorToUse) : editor (editorToUse) {}

        void paint (juce::Graphics& g) override;

    private:
        GabberKickEditor& editor;
    };

    //==========================================================================
    Patch readPatch() const;

    int getStageCount() const  { return (int) readPatch().stages.size(); }

    void edit (const std::function<void (Patch&)>& apply);

    void buildSource();

    void buildOutput();

    void exportWav();

    void moveStage (int from, int to);

    void selectStage (int index);

    void refreshFromPlugin (plugins::GabberKickTarget&) override;

    juce::TextButton hit { "HIT" }, exportButton { TRANS ("Export WAV") };
    juce::ToggleButton normalize { "Normalize" };
    juce::Label status, noStages;
    std::unique_ptr<Graph> pitchGraph, ampGraph;
    std::unique_ptr<KnobSection> sourceKnobs, outputKnobs;
    std::unique_ptr<Waveform> waveform;
    std::unique_ptr<StageTabs> stageTabs;
    std::unique_ptr<StagePanel> stagePanel;
    int selectedStage = 0;
    std::unique_ptr<FileChooser> chooser;
    juce::Rectangle<int> sourceArea, outputArea, stageArea, stagesLabelArea;
    std::uint64_t seenRevision = 0;
    std::shared_ptr<const plugins::GabberKickTarget::RenderedKick> seenKick;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GabberKickEditor)
};

} // namespace carve::app
