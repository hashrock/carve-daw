#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include <juce_dsp/juce_dsp.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TouchUi.h"
#include "plugins/MasterAnalyzerPlugin.h"
#include "plugins/ReferencePlayerPlugin.h"

namespace carve::app
{

// The mastering analyzer: what comes out of the master, measured the ways a
// finished track is judged.
//
//   Loudness   momentary, short-term and integrated LUFS (BS.1770), the
//              loudness range, true peak and the peak-to-loudness ratio,
//              each against a delivery target -- a streaming service's, a
//              broadcaster's -- and the last minute of it as a graph.
//   Spectrum   1/6-octave smoothed, tilted 4.5 dB/oct by default (so a mix
//              that sounds balanced draws roughly flat), with peak hold and
//              the reference's long-term spectrum laid over it at the level
//              it is played at.
//   Stereo     a vectorscope, the correlation (below zero: something will
//              vanish in mono), the balance and the peaks.
//
// It reads MasterAnalyzerPlugin, which measures what is heard -- so on the
// reference (A/B), it measures that.
class AnalyzerComponent : public juce::Component,
                          private juce::Timer
{
public:
    AnalyzerComponent (plugins::MasterAnalyzerPlugin& analyzerToRead, plugins::ReferencePlayerPlugin* referenceToRead);

    void paint (juce::Graphics& g) override;

    void resized() override;

private:
    static constexpr juce::uint32 background = 0xff232327, panel = 0xff2a2a31, plot = 0xff1d1d22, grid = 0xff34343d,
                                  text = 0xfff0f0f4, dim = 0xffb8b8c0, faint = 0xff6c6c78, accent = 0xffe0a24f,
                                  good = 0xff6cc47a, warn = 0xffe0a24f, bad = 0xffe0604f, cool = 0xff6aa8e0, teal = 0xff5fc4b8;
    static constexpr int titleHeight = 24;
    static constexpr int fftOrder = 13, fftSize = 1 << fftOrder;
    static constexpr float lowHz = 20.0f, highHz = 20000.0f, topDb = -10.0f, bottomDb = -100.0f;

    struct Target
    {
        const char* name;
        double lufs, truePeak;
    };

    static const std::vector<Target>& targets();

    const Target& target() const  { return targets()[(size_t) juce::jlimit (0, (int) targets().size() - 1, targetBox.getSelectedId() - 1)]; }

    plugins::MasterAnalyzerPlugin* get() const  { return dynamic_cast<plugins::MasterAnalyzerPlugin*> (analyzer.get()); }

    void paintPanel (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title) const;

    static juce::String lufsText (double v, int decimals = 1);

    //==========================================================================
    void paintLoudness (juce::Graphics& g) const;

    //==========================================================================
    void paintHistory (juce::Graphics& g) const;

    //==========================================================================
    juce::Rectangle<float> spectrumPlot() const;

    float xForHz (float hz, juce::Rectangle<float> p) const;

    float yForDb (float db, juce::Rectangle<float> p) const;

    // For each pixel column, the FFT bins its band covers.
    void buildColumns();

    float columnDb (const std::vector<float>& binPower, const auto& column) const
    {
        double sum = 0.0;

        for (int b = column.first; b <= column.last; ++b)
            sum += binPower[(size_t) b];

        const auto db = 10.0 * std::log10 (sum / (column.last - column.first + 1) + 1.0e-20);
        return (float) db + slopeDbPerOctave * std::log2 (column.hz / 1000.0f);
    }

    void paintSpectrum (juce::Graphics& g);

    //==========================================================================
    void paintStereo (juce::Graphics& g) const;

    //==========================================================================
    void timerCallback() override;

    te::SafeSelectable<te::Plugin> analyzer;
    plugins::ReferencePlayerPlugin* reference;

    juce::ComboBox targetBox, smoothingBox, slopeBox, speedBox;
    juce::TextButton resetButton { TRANS ("Reset") };
    juce::ToggleButton resetOnPlay { TRANS ("Reset on play") }, holdToggle { TRANS ("Hold") }, referenceToggle { TRANS ("Reference") };

    juce::Rectangle<int> loudnessArea, historyArea, spectrumArea, stereoArea;

    plugins::MasterAnalyzerPlugin::Readings readings;
    double shownPeak[2] { -INFINITY, -INFINITY };

    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) fftSize, juce::dsp::WindowingFunction<float>::hann, false };
    std::vector<float> frame, power, left, right, hold, historyMomentary, historyShortTerm;

    struct Column { float hz = 0.0f; int first = 1, last = 1; };
    std::vector<Column> columns;
    bool columnsDirty = true;
    float slopeDbPerOctave = 4.5f;

    static constexpr int scopePoints = 2048;
    float scopeScale = 1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AnalyzerComponent)
};

//==============================================================================
// The analyzer as a window of its own, resizable, remembered where it was.
class AnalyzerWindow : public juce::DocumentWindow
{
public:
    AnalyzerWindow (te::Engine& engine, plugins::MasterAnalyzerPlugin& analyzer, plugins::ReferencePlayerPlugin* reference,
                    std::function<void()> onCloseCallback, std::function<bool (const juce::KeyPress&)> keyHandler);

    void closeButtonPressed() override  { if (onClose) onClose(); }

    bool keyPressed (const juce::KeyPress& key) override;

    void moved() override    { juce::DocumentWindow::moved(); storeBounds(); }
    void resized() override  { juce::DocumentWindow::resized(); storeBounds(); }

private:
    static constexpr const char* boundsKey = "analyzerWindowBounds";

    void storeBounds();

    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    std::unique_ptr<juce::PropertiesFile> settings;
    AnalyzerComponent content;
    bool boundsAreLive = false;
};

} // namespace carve::app
