#pragma once

#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

#include "Fonts.h"
#include "InstrumentGraphs.h"
#include "KnobPanel.h"
#include "InstrumentFxPanels.h"
#include "InstrumentEditorBase.h"
#include "PresetManager.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

namespace bass = plugins::bass;

// The Electric Bass panel, laid out as a bassist thinks about the sound:
//
//   Right Hand   the string from the bridge to the 12th fret. The dot is where
//                it is plucked -- the harmonics with a node there drop out, and
//                the comb above the string shows which -- and the shaded
//                stretch at the bridge is the palm muting it.
//   Tone         the note's harmonics as they are 150ms in, against what was
//                recorded. Three handles, the way an EQ's are: Tone tilts the
//                whole spectrum about 200Hz, Body lifts the lowest harmonics,
//                Fret Buzz the exact-harmonic rattle in its own colour.
//   Sustain      the note's level over time; the tail's handle stretches it.
//   Left Hand    what a note played over a held one does: pluck again, hammer
//                on (pull off going down) or slide, drawn as the pitch it
//                takes, with the slide's time and the fret tap's level on it.
//
// Every drawing is computed by the plugin's own decoder for the last note
// played (E1 until one is), so what it shows is what that note will do.
class ElectricBassEditor : public InstrumentEditorBase<plugins::ElectricBassTarget>
{
public:
    using Plugin = plugins::ElectricBassTarget;
    using Technique = Plugin::Technique;

    static constexpr int defaultWidth = 920, defaultHeight = 560 + 6 + BassAmpPanel<plugins::ElectricBassTarget>::preferredHeight;

    explicit ElectricBassEditor (plugins::PluginRef);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    int getFoldedHeight (int width) const override;
    void layOutFolded (juce::Rectangle<int> area);

    static constexpr int foldedStringHeight = 164, foldedKnobsHeight = 98, foldedGraphHeight = 200, foldedLeftHandHeight = 260;

    static constexpr int margin = 6;

    //==========================================================================
    // Dragging one of the plugin's parameters from a drawing: a gesture per
    // drag, so automation recording sees one move.
    struct ParamDrag
    {
        plugins::ParameterPtr parameter;
        float startValue = 0.0f;

        void begin (plugins::ParameterPtr p);

        void set (float value);

        void end();
    };

    static void resetParameter (plugins::Parameter& p);

    //==========================================================================
    void refreshFromPlugin (Plugin&) override;

    void refresh();

    //==========================================================================
    // The string, bridge on the left, out to the 12th fret.
    class StringGraph : public graphs::HandleGraph
    {
    public:
        explicit StringGraph (ElectricBassEditor& e);

    protected:
        static constexpr float span = 0.5f;          // bridge to 12th fret
        static constexpr float muteWidth = 0.12f;    // how far the hand reaches at full mute

        float xFor (float position) const;

        float positionFor (float x) const;

        float stringY() const  { return getPlotArea().getY() + getPlotArea().getHeight() * 0.68f; }

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        std::vector<Handle> getHandles() override;

        void beginDrag (int handle) override;

        void dragHandle (int handle, juce::Point<float> position, juce::Point<float>) override;

        void endDrag (int) override  { drag.end(); }

        void resetHandle (int handle) override;

    private:
        ElectricBassEditor& editor;
        ParamDrag drag;
    };

    //==========================================================================
    // The harmonics 150ms in, on a log frequency axis.
    class SpectrumGraph : public graphs::HandleGraph
    {
    public:
        explicit SpectrumGraph (ElectricBassEditor& e);

    protected:
        static constexpr double at = 0.15, lowHz = 30.0, highHz = 8000.0;
        static constexpr float topDb = 6.0f, bottomDb = -84.0f, handleBaseDb = -24.0f, toneHz = 5000.0f;

        juce::Rectangle<float> getPlotArea() const override  { return getLocalBounds().toFloat().withTrimmedBottom (16.0f); }

        float xFor (double hz) const;

        float yFor (double db) const;

        float dbPerPixel() const  { return (topDb - bottomDb) / (getPlotArea().getHeight() - 4.0f); }

        // Everything against the recorded note's loudest harmonic.
        double reference() const;

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        void paintOverlay (juce::Graphics& g, juce::Rectangle<float> plot) override;

        double buzzHz() const;

        std::vector<Handle> getHandles() override;

        void beginDrag (int handle) override;

        void dragHandle (int handle, juce::Point<float>, juce::Point<float> delta) override;

        void endDrag (int) override  { drag.end(); }

        void resetHandle (int handle) override;

    private:
        ElectricBassEditor& editor;
        ParamDrag drag;
    };

    //==========================================================================
    // The level over time, on a square-root time axis.
    class EnvelopeGraph : public graphs::HandleGraph
    {
    public:
        explicit EnvelopeGraph (ElectricBassEditor& e);

    protected:
        static constexpr double axisSeconds = 9.0;
        static constexpr float topDb = 6.0f, bottomDb = -66.0f;

        juce::Rectangle<float> getPlotArea() const override  { return getLocalBounds().toFloat().withTrimmedBottom (16.0f); }

        float xFor (double t) const;

        double secondsFor (float x) const;

        float yFor (double db) const;

        double reference() const;

        static double lengthOf (const bass::Voice& v);

        juce::Path curve (const bass::Voice& v) const;

        // Where the note has fallen 40dB under its start.
        double tailSeconds (const bass::Voice& v) const;

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        void paintOverlay (juce::Graphics& g, juce::Rectangle<float> plot) override;

        std::vector<Handle> getHandles() override;

        void beginDrag (int) override;

        void dragHandle (int, juce::Point<float> position, juce::Point<float>) override;

        void endDrag (int) override  { drag.end(); }

        void resetHandle (int) override;

    private:
        ElectricBassEditor& editor;
        ParamDrag drag;
        double startSeconds = 1.0;
    };

    //==========================================================================
    // What happens to the pitch when a note is played over a held one: a step
    // (pluck, hammer) or a glide (slide). The handle on the glide's end is
    // Slide Time; on the hammer's step, the fret tap's level.
    class LegatoGraph : public graphs::HandleGraph
    {
    public:
        explicit LegatoGraph (ElectricBassEditor& e);

    protected:
        static constexpr double axisSeconds = 0.9, changeAt = 0.2;

        float xFor (double t) const;

        double secondsFor (float x) const;

        float lowY() const   { return getPlotArea().getBottom() - 22.0f; }
        float highY() const  { return getPlotArea().getY() + 26.0f; }

        // The slide's level, drawn as a line falling from the pitch line's
        // right end: how far a slide this long would fall untouched (the
        // dashed line) and how far it falls with Slide Hold (the solid one).
        static constexpr float slideDropDb = 12.0f;
        float levelY (float dropDb) const   { return lowY() - 26.0f + dropDb * 2.2f; }

        float tapTop (float tapDb) const;

        void paintPlot (juce::Graphics& g, juce::Rectangle<float> plot) override;

        std::vector<Handle> getHandles() override;

        void beginDrag (int handle) override;

        void dragHandle (int handle, juce::Point<float> position, juce::Point<float> delta) override;

        void endDrag (int) override  { drag.end(); }

        void resetHandle (int handle) override;

    private:
        ElectricBassEditor& editor;
        ParamDrag drag;
    };

    //==========================================================================
    StringGraph string;
    SpectrumGraph spectrum;
    EnvelopeGraph envelope;
    LegatoGraph legato;
    BassAmpPanel<Plugin> amp;
    std::unique_ptr<ParameterKnob> attackKnob, evenKnob, tuneKnob, levelKnob, outFretsKnob;
    std::array<juce::TextButton, Plugin::numTechniques> techniqueButtons;
    juce::ToggleButton monoButton { "Mono" }, fretlessButton { "Fretless" };
    juce::TextButton playButton { "Play" };
    juce::Label noteLabel;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> panels;

    // What the drawings are of: a note, its voice as the knobs stand, and as
    // recorded. Message thread only.
    int shownNote = 28;
    float shownVelocity = 0.75f;
    bass::Spec spec;
    bass::Voice current, recorded;
    std::array<double, 12> lastKey {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ElectricBassEditor)
};

} // namespace carve::app
