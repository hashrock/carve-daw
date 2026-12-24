#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchMetrics.h"

namespace carve::app
{

class PianoRollComponent;

// Bar/beat ruler drawn above the roll.
//
// It is a sibling of the roll's Viewport rather than a strip inside the roll,
// because it has to stay put while the roll scrolls vertically. Alignment is
// kept by drawing in the roll's own coordinates shifted by the viewport's
// horizontal scroll offset, so the two cannot disagree about where a beat is;
// the owner feeds it that offset whenever the visible area moves.
class PianoRollRuler : public juce::Component
{
public:
    explicit PianoRollRuler (const PianoRollComponent& rollToFollow);

    static constexpr int preferredHeight = forTouch (20, 28);

    // A press (or a scrub drag) landed on this pattern beat: the owner moves
    // the transport there. The ruler itself has no idea where in the song the
    // pattern is placed, so all it reports is the beat.
    std::function<void (double patternBeat)> onSeek;

    // The pattern's end carries a handle: dragging it sets the length, in
    // whole bars. Started fires once per drag (one undo step a drag), then
    // Dragged with each new length the pointer asks for.
    std::function<void()> onLengthDragStarted;
    std::function<void (double lengthBeats)> onLengthDragged;

    // Tapped rather than dragged, on a touch screen: the length by presses
    // (PatternLengthPanel). Where it is, for what opens to point at.
    std::function<void (juce::Rectangle<int> handle)> onLengthTapped;

    // The room the handle takes past the pattern's end, which on a touch
    // screen the roll leaves there (PianoRollComponent::setEndRoom).
    float getLengthHandleWidth() const;

    // What the handle says, e.g. "2 bars  8 beats": the owner knows the song,
    // and so whether its bars vary.
    void setLengthLabel (const juce::String&);

    // x coordinate of the roll that sits at this component's left edge
    void setScrollOffset (int offsetX);

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void seekTo (float x);
    juce::Rectangle<float> lengthHandleBounds() const;
    bool isOverLengthHandle (juce::Point<float>) const;

    const PianoRollComponent& roll;
    int scrollOffset = 0;
    juce::String lengthLabel;
    bool draggingLength = false;
};

} // namespace carve::app
