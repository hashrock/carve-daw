#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app::fingerreach
{

// How far round what is drawn a finger still has hold of it, on the piano
// roll and the playlist alike.
//
// The reach is for drags. A tap or a long press goes by what is drawn where
// it lands, or the cell beside a note just put down could not be tapped for
// the next one.
constexpr float leastReach = 44.0f;      // of something selected, each way
constexpr float thinWidth = 24.0f;       // narrower than this, a tap just beside it means it
constexpr float besideThin = 6.0f;

inline juce::Rectangle<float> around (juce::Rectangle<float> bounds)
{
    return bounds.withSizeKeepingCentre (juce::jmax (leastReach, bounds.getWidth()), juce::jmax (leastReach, bounds.getHeight()));
}

inline bool isJustBeside (juce::Rectangle<float> bounds, juce::Point<float> position)
{
    return bounds.getWidth() < thinWidth && bounds.expanded (besideThin, 0.0f).contains (position);
}

// How far the view goes at a tick with a dragging finger at `at`, along one
// axis of a view from `low` to `high`: nothing until it is close to an edge
// and has come towards it, since what is picked up may lie there already.
inline int edgeStep (int at, int from, int low, int high)
{
    constexpr int nearEdge = 32, most = 14, slop = 10;

    if (high - low < nearEdge * 3)
        return 0;

    const auto step = [] (int depth) { return juce::jmin (most, 1 + depth * (most - 1) / nearEdge); };

    if (at < low + nearEdge && at < from - slop)
        return -step (low + nearEdge - at);

    if (at > high - nearEdge && at > from + slop)
        return step (at - (high - nearEdge));

    return 0;
}

} // namespace carve::app::fingerreach
