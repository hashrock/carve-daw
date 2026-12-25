#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app::fingerreach
{

// How far round what is drawn a finger still has hold of it, on the piano
// roll and the playlist alike.
//
// The grip that sets a length stands off the right edge of what is selected
// rather than on it: a sixteenth is narrower than a fingertip, and a grip
// inside it would leave nothing to move it by. These reaches are for drags
// and long presses. A tap goes by what is drawn where it lands, or the cell
// beside a note just put down could not be tapped for the next one.
constexpr float gripWidth = 28.0f;       // what takes hold
constexpr float gripShown = 16.0f;       // what is seen of it
constexpr float leastReach = 44.0f;      // of something selected, each way
constexpr float thinWidth = 24.0f;       // narrower than this, a tap just beside it means it
constexpr float besideThin = 6.0f;

inline juce::Rectangle<float> around (juce::Rectangle<float> bounds)
{
    return bounds.withSizeKeepingCentre (juce::jmax (leastReach, bounds.getWidth()), juce::jmax (leastReach, bounds.getHeight()));
}

inline juce::Rectangle<float> gripBeside (juce::Rectangle<float> bounds)
{
    return around (bounds).withX (bounds.getRight()).withWidth (gripWidth);
}

inline bool isJustBeside (juce::Rectangle<float> bounds, juce::Point<float> position)
{
    return bounds.getWidth() < thinWidth && bounds.expanded (besideThin, 0.0f).contains (position);
}

inline void paintGrip (juce::Graphics& g, juce::Rectangle<float> bounds)
{
    const auto shown = juce::Rectangle<float> (gripShown, juce::jlimit (22.0f, 32.0f, bounds.getHeight()))
                           .withPosition (bounds.getRight() + 1.0f, 0.0f)
                           .withCentre ({ bounds.getRight() + 1.0f + gripShown * 0.5f, bounds.getCentreY() });

    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.fillRoundedRectangle (shown.expanded (1.5f), 6.0f);
    g.setColour (juce::Colours::white);
    g.fillRoundedRectangle (shown, 5.0f);
    g.setColour (juce::Colour (0xff3a3a40));

    for (const float x : { -2.5f, 2.5f })
        g.fillRect (juce::Rectangle<float> (1.5f, shown.getHeight() * 0.45f).withCentre (shown.getCentre().translated (x, 0.0f)));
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
