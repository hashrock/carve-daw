#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Palette.h"
#include "TouchUi.h"
#include "visual/VisualRenderer.h"

namespace carve::app
{

// Over the preview of a clip that can be put anywhere in the frame: what it
// shows is dragged to where it goes. Only on the thing itself is the mouse
// taken. The rest of the preview is the panel's, which a finger scrolls by.
class VisualPlaceHandle final : public juce::Component
{
public:
    // Where the clip is to be now, across and down (0..1, as VisualLook has
    // them); `first` as a drag begins to move it.
    std::function<void (juce::Point<float> place, bool first)> onMove;
    std::function<void()> onDragDone;

    VisualPlaceHandle()
    {
        // Its drags are not the viewport's to scroll by.
        setViewportIgnoreDragFlag (true);
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        setWantsKeyboardFocus (false);
    }

    // The thing at rest in the frame's pixels, and the place that puts it there.
    void setThing (juce::Rectangle<float> boundsInFrame, visual::VideoSize newFrame, juce::Point<float> newPlace)
    {
        if (thing == boundsInFrame && frame == newFrame && place == newPlace)
            return;

        thing = boundsInFrame;
        frame = newFrame;
        place = newPlace;
        repaint();
    }

    // In this component's pixels.
    juce::Rectangle<float> getThingArea() const
    {
        const auto area = getFrameArea();
        const auto scale = area.getWidth() / (float) frame.width;
        return (thing * scale).translated (area.getX(), area.getY());
    }

    bool isCentred() const  { return isDragging && std::abs (thing.getCentreX() - (float) frame.width * 0.5f) < 0.5f; }

    bool hitTest (int x, int y) override
    {
        return ! thing.isEmpty() && getThingArea().expanded (forTouch (3.0f, 10.0f)).contains ((float) x, (float) y);
    }

    void paint (juce::Graphics& g) override
    {
        if (thing.isEmpty())
            return;

        g.setColour (juce::Colours::white.withAlpha (isDragging ? 0.8f : 0.35f));
        g.drawRect (getThingArea().expanded (3.0f), 1.0f);   // clear of the letters

        if (isCentred())
        {
            const auto area = getFrameArea();
            g.setColour (palette::accent());
            g.drawLine (area.getCentreX(), area.getY(), area.getCentreX(), area.getBottom(), 1.0f);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        // Another finger, while one is at it.
        if (source >= 0 || e.mods.isPopupMenu())
            return;

        source = e.source.getIndex();
        startThing = thing;
        startPlace = place;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.source.getIndex() != source || thing.isEmpty())
            return;

        // A press that wavers is not a move.
        if (! isDragging && e.getDistanceFromDragStart() < forTouch (2, 6))
            return;

        const bool first = ! std::exchange (isDragging, true);
        const juce::Point<float> size ((float) frame.width, (float) frame.height);
        const auto scale = getFrameArea().getWidth() / size.x;
        auto by = e.getOffsetFromDragStart().toFloat() / scale;

        // The middle of the frame draws it in.
        if (const auto toMiddle = size.x * 0.5f - startThing.getCentreX(); std::abs (by.x - toMiddle) * scale < forTouch (4.0f, 7.0f))
            by.x = toMiddle;

        // Some of it stays in the frame, to be taken hold of again.
        const auto keepIn = [] (float moved, float from, float to, float length)
        {
            const auto least = length * 0.1f;
            return juce::jlimit (std::min (0.0f, least - to), std::max (0.0f, length - least - from), moved);
        };
        by.x = keepIn (by.x, startThing.getX(), startThing.getRight(), size.x);
        by.y = keepIn (by.y, startThing.getY(), startThing.getBottom(), size.y);

        if (onMove)
            onMove ({ juce::jlimit (0.0f, 1.0f, startPlace.x + by.x / size.x),
                      juce::jlimit (0.0f, 1.0f, startPlace.y + by.y / size.y) }, first);

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.source.getIndex() != source)
            return;

        source = -1;

        if (std::exchange (isDragging, false) && onDragDone)
            onDragDone();

        repaint();
    }

private:
    juce::Rectangle<float> getFrameArea() const  { return visual::getFrameArea (getLocalBounds().toFloat(), frame); }

    juce::Rectangle<float> thing, startThing;
    visual::VideoSize frame;
    juce::Point<float> place, startPlace;
    int source = -1;
    bool isDragging = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VisualPlaceHandle)
};

} // namespace carve::app
