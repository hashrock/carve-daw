#pragma once

#include <juce_core/juce_core.h>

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
