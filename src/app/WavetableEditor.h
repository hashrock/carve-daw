#pragma once

#include <array>
#include <functional>
#include <memory>

#include "FileChooser.h"
#include "Fonts.h"
#include "InstrumentEditor.h"
#include "Knobs.h"
#include "TouchUi.h"
#include "WavetableControls.h"

namespace carve::app
{

namespace wt = kernels::wt;

// The Wavetable synth's editor. Across the top, the two oscillators, each a
// picture of its table -- the frames stacked back to front, the one being
// played lit -- over its knobs; below them the sub and noise, the filter,
// envelopes, LFOs and the modulation matrix, as knob sections.
//
// A table is picked from a menu of the factory ones by category, or imported
// from an audio file (a Serum or WaveEdit table, an AKWF single cycle).
//
// It edits the synth through WavetableControls, so it knows nothing of the
// engine: in the app that is the plugin in the song
// (WavetablePluginControls.h), in the UI playground
// (StandaloneWavetable) a synth of its own. So it is an InstrumentEditor, which
// knows nothing of the engine either, rather than an InstrumentEditorBase.
class WavetableEditor : public InstrumentEditor,
                        private juce::Timer
{
public:
    explicit WavetableEditor (std::unique_ptr<WavetableControls>);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    int getFoldedHeight (int width) const override;

    static constexpr int minWidth = 720;
    static constexpr int margin = 6;

    //==========================================================================
    // A table, drawn as its frames receding back and up to the right, with
    // the frame the oscillator is at lit. Clicking the name picks another.
    class WaveView : public juce::Component
    {
    public:
        WaveView (WavetableEditor& e, int oscIndex);

        void update (std::shared_ptr<const wt::Table> newTable, float knobPosition, float livePosition, bool enabled);

        void resized() override  { rebuildFrames(); }

        void paint (juce::Graphics& g) override;

        void mouseDown (const juce::MouseEvent& e) override;

        void setMessage (const juce::String& text)  { message = text; repaint(); }

    private:
        static constexpr int labelHeight = 22;
        static constexpr int pointsPerFrame = 160;
        static constexpr int maxDrawnFrames = 20;

        juce::Rectangle<float> plotArea() const;

        // Where frame f (0..1 through the table) sits: further back is higher and to the right.
        juce::Rectangle<float> frameArea (float depth) const;

        juce::Path framePath (float pos) const;

        void rebuildFrames();

        void showTableMenu();

        void chooseFile();

        static constexpr int importId = 10000;

        WavetableEditor& editor;
        const int osc;
        std::shared_ptr<const wt::Table> table;
        std::vector<juce::Path> framePaths;
        float position = -1.0f, live = -1.0f;
        bool on = true;
        juce::String message;
        juce::Rectangle<int> nameArea;
        std::unique_ptr<FileChooser> chooser;
    };

    //==========================================================================
    class OscPanel : public juce::Component
    {
    public:
        OscPanel (WavetableEditor& e, int oscIndex);

        int getPreferredWidth() const   { return section.getPreferredWidth(); }
        int getPreferredHeight() const  { return viewHeight + 4 + section.getPreferredHeight(); }
        int getHeightFor (int width) const  { return viewHeight + 4 + section.getHeightFor (width); }

        void resized() override;

        static constexpr int viewHeight = 150;

        WaveView view;
        KnobSection section;
    };

    void timerCallback() override;

    int getPresetBarHeight() const  { return presetBar != nullptr ? presetBar->getHeight() : 0; }

    // First, so the knobs, which hold its parameters, go before it.
    std::unique_ptr<WavetableControls> controls;
    std::unique_ptr<juce::Component> presetBar;   // may be null
    std::array<std::unique_ptr<OscPanel>, 2> oscPanels;
    KnobPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetableEditor)
};

} // namespace carve::app
