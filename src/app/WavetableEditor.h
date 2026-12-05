#pragma once

#include <array>
#include <functional>
#include <memory>

#include "Fonts.h"
#include "KnobPanel.h"
#include "PresetManager.h"
#include "TouchUi.h"
#include "plugins/WavetableDsp.h"
#include "plugins/WavetablePlugin.h"

namespace carve::app
{

namespace wt = plugins::wt;

// The Wavetable synth's editor. Across the top, the two oscillators, each a
// picture of its table -- the frames stacked back to front, the one being
// played lit -- over its knobs; below them the sub and noise, the filter,
// envelopes, LFOs and the modulation matrix, as knob sections.
//
// A table is picked from a menu of the factory ones by category, or imported
// from an audio file (a Serum or WaveEdit table, an AKWF single cycle).
class WavetableEditor : public juce::Component,
                        private juce::Timer
{
public:
    // Plays a note through the generator's track. Wired by the generator window.
    std::function<void (int note, int velocity)> onPreviewNote;

    explicit WavetableEditor (plugins::WavetablePlugin& synthToEdit);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static constexpr int minWidth = 720;
    static constexpr int margin = 6;

    plugins::WavetablePlugin* getSynth() const  { return dynamic_cast<plugins::WavetablePlugin*> (plugin.get()); }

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
        std::unique_ptr<juce::FileChooser> chooser;
    };

    //==========================================================================
    class OscPanel : public juce::Component
    {
    public:
        OscPanel (WavetableEditor& e, int oscIndex);

        int getPreferredWidth() const   { return section.getPreferredWidth(); }
        int getPreferredHeight() const  { return viewHeight + 4 + section.getPreferredHeight(); }

        void resized() override;

        static constexpr int viewHeight = 150;

        WaveView view;
        KnobSection section;
    };

    void timerCallback() override;

    te::SafeSelectable<te::Plugin> plugin;
    PresetBar presetBar;
    std::array<std::unique_ptr<OscPanel>, 2> oscPanels;
    KnobPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WavetableEditor)
};

} // namespace carve::app
