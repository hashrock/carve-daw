#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "EffectPreviewFeed.h"
#include "EffectPreviewGraphs.h"

namespace carve::app
{

// What the EQ's picture reads and edits: its four bands' settings, low to
// high, as the handles a drag goes through. Built by the window's owner from
// the effect's parameters (createEffectGraph).
struct EqualiserSettings
{
    struct Band
    {
        PreviewHandle frequency, gain, q;   // Hz, dB, and Q as it is
        // Whether it ducks under the track on the sidechain, and how far, in
        // dB, zero or less.
        PreviewHandle duck, range;
    };
    std::array<Band, 4> bands;

    // All of them, in the kernel's order.
    PreviewParameters values;
    // The rate the sound runs at, which the curve and the bands' widths are
    // drawn for.
    std::function<double()> sampleRate;
    // False once the effect has left the song: nothing above is called then.
    std::function<bool()> isAvailable;
    // Where the track beside it, which is what the bands duck under, is
    // picked. Null: nothing ducks.
    std::shared_ptr<EffectPreviewFeed> feed;
};

//==============================================================================
// The EQ's response curve, with a handle per band, over the bar's spectrogram
// on the same frequency axis, with the same bands across it.
//
// The curve is the plugin's own (Equaliser::responseDb, from the same filter
// design the plugin runs), so what is drawn is what is being heard rather
// than a second implementation that can drift from it. The frequency axis is
// logarithmic because hearing is: an octave takes the same width whether it
// is the one under 40Hz or the one under 10kHz.
//
// A band can be taken hold of in either picture, and the two move as one. On
// the curve it is a round handle: sideways is frequency, up and down gain. On
// the spectrogram it is a strip as wide as the band is (eqBandEdges), so it
// can be laid over the harmonics it is for: dragged the same way, and by an
// edge for Q. The shelves' strips run to the end of the axis they lift, fading
// out over their slope, with one edge. The wheel over either is Q too, and a
// double-click flattens the band.
//
// A band ducks under the track beside it once the switch under its number is
// pressed. Then a second handle hangs under its first on the curve, at how far
// down it goes: dragged up and down for that. The curve shows the band where
// the playhead is, over the most it goes down here, shaded; the spectrogram,
// in the strip, when it does.
//
// The track they duck under is the one beside it, picked once: in the strip
// over the picture. While no band ducks, picking one is only looking, and the
// song is not touched; once one does, the track beside it is the effect's
// sidechain in the song, and picking another moves that.
//
// Without a preview (setSpectrogram) it is the curve alone.
class EqualiserGraph : public juce::Component,
                       private juce::Timer
{
public:
    explicit EqualiserGraph (EqualiserSettings);

    // The curve's, and with the spectrogram under it.
    static constexpr int curveHeight = 200;
    static constexpr int preferredHeight = curveHeight + 300;

    // What it is drawn over, from the effect's preview.
    void setSpectrogram (std::unique_ptr<SpectrogramPreview>);
    // Off, it is the curve alone (Foresight's badge).
    void showSpectrogram (bool);
    // Not while nobody can see it: then the spectrogram is left as it is.
    void setWorking (bool);
    bool anyDucks() const;

    // A band, and how it is held: by its handle on the curve, or on the
    // spectrogram by its strip or an edge of it.
    enum class Part { none, handle, strip, lowEdge, highEdge, duckSwitch, range };
    struct Grab
    {
        int band = -1;
        Part part = Part::none;

        explicit operator bool() const  { return band >= 0; }
        bool isEdge() const  { return part == Part::lowEdge || part == Part::highEdge; }
        bool operator== (const Grab&) const = default;
    };
    // For the playground's pictures of one held.
    void showHover (Grab g)  { hovered = g; repaint(); }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override;
    void refresh();

    float frequencyToX (float hz) const;
    // Off the plot's ends too, as an edge of a wide band is.
    float unboundedX (double hz) const;
    double unboundedHz (float x) const;
    float gainToY (float db) const;

    juce::Rectangle<float> plotArea() const;
    juce::Rectangle<float> spectrogramArea() const;

    bool isUsable() const  { return settings.isAvailable == nullptr || settings.isAvailable(); }
    double rate() const;
    juce::Point<float> handlePosition (int band) const;
    juce::Point<float> rangePosition (int band) const;
    juce::Rectangle<float> duckSwitchArea (int band) const;
    bool ducks (int band) const;
    SpectrogramPreview* shownSpectrogram() const  { return showsSpectrogram ? spectrogram.get() : nullptr; }
    // Keeps the track beside it and the one the song says it hears the same
    // while a band ducks.
    void matchTracks();

    // A strip across the spectrogram, in pixels: where its centre and its two
    // edges are, and where those are taken hold of (the edges' apart from the
    // centre, however narrow the band). Nothing is at an edge a shelf lacks.
    struct Strip
    {
        float centre = 0.0f, low = 0.0f, high = 0.0f;
        float lowGrip = 0.0f, highGrip = 0.0f;
        bool hasLow = true, hasHigh = true;
    };
    Strip stripFor (int band) const;

    Grab grabAt (juce::Point<float>) const;
    void hover (Grab);

    void paintCurve (juce::Graphics&);
    void paintDuckSwitch (juce::Graphics&, int band, bool held);
    void paintStrips (juce::Graphics&);
    void paintReadout (juce::Graphics&);

    // The gestures a drag makes, one undo step for both of a band's settings.
    void beginDrag (Grab);
    void endDrag();

    EqualiserSettings settings;
    std::unique_ptr<SpectrogramPreview> spectrogram;
    bool showsSpectrogram = true;
    bool working = true;

    // As matchTracks last found them, to tell the user's pick from an undo.
    juce::String matchedOverlay;
    std::optional<bool> matchedDucking;   // empty before the first

    Grab hovered, dragged;
    // Where a drag started, and what it moves from: the pointer's way is
    // added to these, so taking hold never moves anything by itself.
    juce::Point<float> dragFrom;
    float startX = 0.0f, startGain = 0.0f, startEdgeX = 0.0f, startRange = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EqualiserGraph)
};

} // namespace carve::app
