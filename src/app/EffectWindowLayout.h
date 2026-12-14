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

} // namespace carve::app
