#pragma once

#include <algorithm>
#include <cmath>
#include <utility>

#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>

namespace carve::app
{

// How tall an effect window draws its picture (the EQ's curve, a dynamics
// preview) above the parameters: as tall as it wants while the window has
// the room, and otherwise shorter, down to `minimum` -- the knobs keep their
// height and the picture gives way. A knob inside a scrolling list fights
// the scroll for every drag on a touch screen, and a window cut down to the
// iPad's screen is where room runs out.
//
// `room`: the window's height less everything but the picture and the
// parameters, and less the parameters' own height.
inline int fittedGraphHeight (int wanted, int room, int minimum)
{
    return juce::jmax (juce::jmin (wanted, minimum), juce::jmin (wanted, room));
}

// How wide an effect window with a preview is, for parameters `panelWidth`
// wide: the picture is what the window is for, and the knobs under it keep
// their size.
inline int previewWindowWidth (int panelWidth)
{
    return juce::jmax (480, juce::roundToInt ((float) panelWidth * 1.45f));
}

// The Bus Compressor's curve beside its knobs: about as wide as the knobs'
// rows are tall, and within what previewWindowWidth leaves them.
constexpr int compressorCurveWidth = 136;

// Where a picture beside the parameters goes in the column left for it: level
// with their panels, down to the last of them or the window's edge.
inline juce::Rectangle<int> besideBounds (juce::Rectangle<int> column, int parametersHeight)
{
    return column.withHeight (juce::jmin (column.getHeight(), parametersHeight)).withTrimmedLeft (6).withTrimmedTop (6).withTrimmedBottom (12);
}

// Where an EQ band at `hz` with this Q begins and ends, in Hz: the points a
// peak has half its dB at, as the Audio EQ Cookbook (kernels/effects/
// Equaliser.cpp) defines its Q; for a shelf, the same stretch, which its
// slope takes up. Exact at any frequency: the filter is designed in
// tan (pi hz / rate), where the two lie at equal ratios either side of the
// centre, so near the top of the range they close up as the filter does.
inline std::pair<double, double> eqBandEdges (double hz, double q, double sampleRate)
{
    const auto warped = [sampleRate] (double f)
    { return std::tan (juce::MathConstants<double>::pi * std::min (f / sampleRate, 0.49)); };
    const auto half = 0.5 / std::max (1.0e-3, q);
    const auto ratio = half + std::sqrt (half * half + 1.0);
    const auto back = [sampleRate] (double w) { return sampleRate * std::atan (w) / juce::MathConstants<double>::pi; };
    const auto centre = warped (hz);
    return { back (centre / ratio), back (centre * ratio) };
}

// The Q whose edge above (or below) `hz` is at `edgeHz`; `most` for an edge
// at the centre or past it.
inline double eqBandQ (double hz, double edgeHz, double sampleRate, bool above, double most)
{
    const auto warped = [sampleRate] (double f)
    { return std::tan (juce::MathConstants<double>::pi * std::clamp (f / sampleRate, 1.0e-6, 0.4999)); };
    const auto centre = std::tan (juce::MathConstants<double>::pi * std::min (hz / sampleRate, 0.49));
    const auto ratio = above ? warped (edgeHz) / centre : centre / warped (edgeHz);
    return ratio <= 1.0 ? most : std::min (most, 1.0 / (ratio - 1.0 / ratio));
}

// The stretch of the level axis a dynamics preview shows, zoomed and
// scrolled within all of it.
struct LevelRange
{
    static constexpr float floorDb = -60.0f, topDb = 0.0f;
    static constexpr float fullSpanDb = topDb - floorDb, minimumSpanDb = 12.0f;

    float low = floorDb, high = topDb;

    float span() const  { return high - low; }
    bool isFull() const  { return span() >= fullSpanDb - 0.01f; }
    bool isClosest() const  { return span() <= minimumSpanDb + 0.01f; }
    bool contains (float db) const  { return db >= low && db <= high; }

    // `factor` below 1 zooms in. `db` keeps its place in the picture, unless
    // that would show past either end of the axis.
    void zoomAround (float db, float factor)
    {
        const auto place = (juce::jlimit (low, high, db) - low) / span();
        const auto wanted = juce::jlimit (minimumSpanDb, fullSpanDb, span() * factor);
        const auto anchor = juce::jlimit (low, high, db);
        moveTo (anchor - wanted * place, wanted);
    }

    void scrollTo (float newLow)  { moveTo (newLow, span()); }

    // Grid lines this far apart: a handful, however far it is zoomed in.
    float gridStep() const  { return span() > 36.0f ? 12.0f : span() > 18.0f ? 6.0f : 3.0f; }

private:
    void moveTo (float newLow, float newSpan)
    {
        low = juce::jlimit (floorDb, topDb - newSpan, newLow);
        high = low + newSpan;
    }
};

} // namespace carve::app
