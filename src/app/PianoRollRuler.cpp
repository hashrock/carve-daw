#include <cmath>

#include "base/PerfProbe.h"
#include "PianoRollRuler.h"
#include "TimelineView.h"
#include "PianoRollComponent.h"
#include "PianoRollDrawing.h"
#include "Fonts.h"

namespace carve::app
{

using pianoroll::isMultipleOf;

PianoRollRuler::PianoRollRuler (const PianoRollComponent& rollToFollow)
    : roll (rollToFollow)
{
}

void PianoRollRuler::setScrollOffset (int offsetX)
{
    if (offsetX != scrollOffset)
    {
        scrollOffset = offsetX;
        repaint();
    }
}

void PianoRollRuler::seekTo (float x)
{
    if (! onSeek)
        return;

    // The ruler shows the roll shifted by the scroll offset, so a click maps
    // back through the roll's own geometry. Clamped rather than rejected:
    // pressing past either end means "from the start" / "from the end".
    const auto beat = juce::jlimit (0.0, roll.getLengthBeats(),
                                    roll.xToBeat (x + (float) scrollOffset));
    onSeek (beat);
}

void PianoRollRuler::setLengthLabel (const juce::String& text)
{
    if (text != lengthLabel)
    {
        lengthLabel = text;
        repaint();
    }
}

int PianoRollRuler::getLengthHandleWidth() const
{
    const auto font = juce::Font (uiFont (fonts::small, juce::Font::bold));
    return (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, lengthLabel)) + 22;
}

// A tab hanging off the end line, on its right while there is room there and
// on its left once the end is at the ruler's right edge. On a touch screen
// always on its right: the roll scrolls far enough to show it, and on a phone
// it would cover the last bar.
juce::Rectangle<float> PianoRollRuler::lengthHandleBounds() const
{
    const auto endX = roll.beatToX (roll.getLengthBeats()) - (float) scrollOffset;
    const auto width = (float) getLengthHandleWidth();
    const auto height = (float) getHeight() - 2.0f;
    const bool onRight = isTouchUi || endX + width <= (float) getWidth();

    return { onRight ? endX : endX - width, 1.0f, width, height };
}

bool PianoRollRuler::isOverLengthHandle (juce::Point<float> position) const
{
    const auto endX = roll.beatToX (roll.getLengthBeats()) - (float) scrollOffset;
    return lengthHandleBounds().contains (position) || std::abs (position.x - endX) <= 4.0f;
}

void PianoRollRuler::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (isOverLengthHandle (e.position) ? juce::MouseCursor::LeftRightResizeCursor
                                                    : juce::MouseCursor::NormalCursor);
}

void PianoRollRuler::mouseDown (const juce::MouseEvent& e)
{
    draggingLength = onLengthDragged != nullptr && isOverLengthHandle (e.position);

    if (draggingLength)
    {
        if (onLengthDragStarted)
            onLengthDragStarted();

        return;
    }

    seekTo (e.position.x);
}

void PianoRollRuler::mouseDrag (const juce::MouseEvent& e)
{
    if (! draggingLength)
    {
        seekTo (e.position.x);   // scrub
        return;
    }

    // To the nearest bar line, at least one bar: a pattern is thought of in
    // bars, and the roll's grid lines are where the pointer is aimed.
    const auto beatsPerBar = roll.getBeatsPerBar();
    const auto beat = roll.xToBeat (e.position.x + (float) scrollOffset);
    // Never below what the pattern already is, though: an import can make one
    // longer than the limit, and a drag that reached it would cut the pattern
    // short (spec/midiimport.qnt, lengthLimits).
    const auto ceiling = juce::jmax (maxEditableBars, std::ceil (roll.getLengthBeats() / beatsPerBar));
    const auto bars = juce::jlimit (1.0, ceiling, std::round (beat / beatsPerBar));
    const auto beats = bars * beatsPerBar;

    if (! juce::exactlyEqual (beats, roll.getLengthBeats()))
        onLengthDragged (beats);
}

void PianoRollRuler::mouseUp (const juce::MouseEvent& e)
{
    const bool tapped = isTouchUi && draggingLength && e.mouseWasClicked();
    draggingLength = false;

    if (tapped && onLengthTapped)
        onLengthTapped (lengthHandleBounds().getSmallestIntegerContainer().getIntersection (getLocalBounds()));
}

void PianoRollRuler::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("ruler.paint");
    const auto height = (float) getHeight();
    const auto width = (float) getWidth();

    g.fillAll (juce::Colour (0xff2a2a2f));

    // Everything left of beat 0 sits over the roll's keyboard column, which
    // scrolls away with the content, so the blank corner shrinks with it.
    const auto originX = roll.beatToX (0.0) - (float) scrollOffset;

    if (originX > 0.0f)
    {
        g.setColour (juce::Colour (0xff232327));
        g.fillRect (0.0f, 0.0f, juce::jmin (originX, width), height);
    }

    const auto lengthBeats = roll.getLengthBeats();
    const auto beatsPerBar = roll.getBeatsPerBar();
    const auto pixelsPerBeat = roll.getPixelsPerBeat();

    // Thinned the same way the roll's grid is: beat ticks only while they have
    // room, and bar numbers only every 2nd / 4th / ... bar once the labels
    // would otherwise run into each other.
    const bool drawBeatTicks = pixelsPerBeat >= 18.0;
    int barStep = 1;
    while ((double) barStep * beatsPerBar * pixelsPerBeat < 34.0)
        barStep *= 2;

    // Only walk what can actually land on screen. Stepping by index keeps the
    // marks on the same coordinates the roll's grid uses -- and, as there, the
    // beats and the bars are walked separately, because a bar line only falls
    // on a whole beat in signatures whose bar is a whole number of them.
    const auto firstVisibleBeat = roll.xToBeat ((float) scrollOffset);
    const auto lastVisibleBeat = juce::jmin (lengthBeats,
                                             (double) roll.xToBeat ((float) scrollOffset + width));

    g.setFont (uiFont (fonts::small));

    if (drawBeatTicks)
    {
        const int firstBeat = juce::jmax (0, (int) std::floor (firstVisibleBeat));
        const int lastBeat = (int) std::floor (lastVisibleBeat);

        g.setColour (juce::Colour (0xff43434a));

        for (int beat = firstBeat; beat <= lastBeat; ++beat)
            if (! isMultipleOf ((double) beat, beatsPerBar))
                g.drawVerticalLine ((int) (roll.beatToX ((double) beat) - (float) scrollOffset),
                                    height * 0.65f, height);
    }

    const int firstBar = juce::jmax (0, (int) std::floor (firstVisibleBeat / beatsPerBar));
    const int lastBar = (int) std::floor (lastVisibleBeat / beatsPerBar + 1.0e-9);

    for (int bar = firstBar; bar <= lastBar; ++bar)
    {
        if (bar % barStep != 0)
            continue;

        const auto x = roll.beatToX ((double) bar * beatsPerBar) - (float) scrollOffset;

        g.setColour (juce::Colour (0xff6a6a74));
        g.drawVerticalLine ((int) x, height * 0.35f, height);

        // Bars are numbered from one, as musicians count them. These are the
        // pattern's own bars, not the song's: the pattern is not anchored
        // anywhere, so bar 1 is wherever the pattern starts.
        g.setColour (juce::Colour (0xffa0a0aa));
        g.drawText (juce::String (bar + 1),
                    juce::Rectangle<float> (x + 3.0f, 1.0f,
                                            (float) (beatsPerBar * pixelsPerBeat) - 6.0f,
                                            height * 0.6f),
                    juce::Justification::centredLeft, false);
    }

    // end of the pattern, matching the marker the roll draws
    const auto endX = roll.beatToX (lengthBeats) - (float) scrollOffset;

    if (endX >= 0.0f && endX <= width)
    {
        const auto accent = palette::strongAccent();
        g.setColour (accent);
        g.fillRect (endX - 1.0f, 0.0f, 2.0f, height);

        // The handle: a tab that says how long the pattern is and is what
        // makes it longer.
        if (lengthLabel.isNotEmpty())
        {
            const auto tab = lengthHandleBounds();
            g.setColour (draggingLength ? accent.brighter (0.2f) : accent);
            g.fillRoundedRectangle (tab, 3.0f);

            // a double-headed arrow, then the length
            const auto cy = tab.getCentreY();
            const auto ax = tab.getX() + 5.0f;
            juce::Path arrow;
            arrow.startNewSubPath (ax, cy);
            arrow.lineTo (ax + 9.0f, cy);
            arrow.startNewSubPath (ax + 2.5f, cy - 2.5f);
            arrow.lineTo (ax, cy);
            arrow.lineTo (ax + 2.5f, cy + 2.5f);
            arrow.startNewSubPath (ax + 6.5f, cy - 2.5f);
            arrow.lineTo (ax + 9.0f, cy);
            arrow.lineTo (ax + 6.5f, cy + 2.5f);
            g.setColour (palette::inkOn (accent, juce::Colour (0xff141416)));
            g.strokePath (arrow, juce::PathStrokeType (1.3f));

            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (lengthLabel, tab.withTrimmedLeft (17.0f).withTrimmedRight (3.0f),
                        juce::Justification::centredLeft, false);
        }
    }

    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (getHeight() - 1, 0.0f, width);
}

} // namespace carve::app
