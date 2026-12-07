#include <algorithm>
#include <cmath>

#include "base/PerfProbe.h"
#include "PianoRollVelocityLane.h"
#include "PianoRollComponent.h"
#include "PianoRollDrawing.h"
#include "SelectionModifiers.h"
#include "Fonts.h"

namespace carve::app
{

using pianoroll::noteColour;

PianoRollVelocityLane::PianoRollVelocityLane (PianoRollComponent& rollToEdit)
    : roll (rollToEdit)
{
}

void PianoRollVelocityLane::setScrollOffset (int offsetX)
{
    if (offsetX != scrollOffset)
    {
        scrollOffset = offsetX;
        repaint();
    }
}

void PianoRollVelocityLane::setKinds (std::vector<lanes::Kind> newKinds)
{
    if (newKinds.empty())
        newKinds = { lanes::Kind::velocity };

    kinds = std::move (newKinds);

    if (std::find (kinds.begin(), kinds.end(), kind) == kinds.end())
        kind = lanes::Kind::velocity;

    repaint();
}

void PianoRollVelocityLane::setKind (lanes::Kind newKind)
{
    if (std::find (kinds.begin(), kinds.end(), newKind) == kinds.end())
        newKind = lanes::Kind::velocity;

    if (newKind != kind)
    {
        kind = newKind;
        readout.reset();
        repaint();
    }
}

float PianoRollVelocityLane::originX() const
{
    return roll.beatToX (0.0) - (float) scrollOffset;
}

bool PianoRollVelocityLane::isInGutter (juce::Point<float> position) const
{
    return position.x < originX();
}

void PianoRollVelocityLane::showKindMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader (TRANS ("Lane"));

    for (size_t i = 0; i < kinds.size(); ++i)
    {
        // Controller curves after the note values, set apart.
        if (i > 0 && ! lanes::isPerNote (kinds[i]) && lanes::isPerNote (kinds[i - 1]))
            menu.addSeparator();

        menu.addItem ((int) i + 1, TRANS (lanes::nameOf (kinds[i])), true, kinds[i] == kind);
    }

    juce::Component::SafePointer<PianoRollVelocityLane> safe (this);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                  .withTargetScreenArea (localAreaToGlobal (
                                                      getLocalBounds().withWidth (juce::jmax (1, (int) originX())))),
                        [safe] (int result)
    {
        if (safe == nullptr || result <= 0 || result > (int) safe->kinds.size())
            return;

        const auto chosen = safe->kinds[(size_t) result - 1];
        safe->setKind (chosen);

        if (safe->onKindChanged)
            safe->onKindChanged (chosen);
    });
}

juce::Range<float> PianoRollVelocityLane::barSpan (const model::Note& note) const
{
    const auto x = roll.beatToX (note.getStart()) - (float) scrollOffset;

    // A bar is as wide as its note, down to a floor: zoomed out, or on a very
    // short note, the note's own width is less than a pixel and the bar would
    // be neither visible nor hittable.
    const auto width = juce::jmax (minBarWidth,
                                   (float) (note.getLength() * roll.getPixelsPerBeat()) - 1.0f);

    return { x, x + width };
}

float PianoRollVelocityLane::yForProportion (float proportion) const
{
    return barsBottom() - (barsBottom() - barsTop()) * juce::jlimit (0.0f, 1.0f, proportion);
}

float PianoRollVelocityLane::proportionAtY (float y) const
{
    return juce::jlimit (0.0f, 1.0f, (barsBottom() - y) / juce::jmax (1.0f, barsBottom() - barsTop()));
}

juce::Rectangle<float> PianoRollVelocityLane::barBounds (const model::Note& note) const
{
    const auto span = barSpan (note);
    const auto lo = lanes::minOf (kind), hi = lanes::maxOf (kind);
    const auto value = lanes::valueOf (kind, note);
    const auto top = yForProportion ((float) (value - lo) / (float) juce::jmax (1, hi - lo));

    if (lanes::isBipolar (kind))
    {
        // Up or down from the centre line, which is where zero sits.
        const auto zero = yForProportion ((float) (0 - lo) / (float) juce::jmax (1, hi - lo));
        auto bar = juce::Rectangle<float>::leftTopRightBottom (span.getStart(), juce::jmin (top, zero),
                                                              span.getEnd(), juce::jmax (top, zero));
        return bar.getHeight() < 2.0f ? bar.withSizeKeepingCentre (bar.getWidth(), 2.0f) : bar;
    }

    // A minimum of two pixels so that the lowest value is still something to
    // look at rather than a gap in the row of bars.
    const auto bottom = barsBottom();
    const auto height = juce::jmax (2.0f, bottom - top);
    return { span.getStart(), bottom - height, span.getLength(), height };
}

int PianoRollVelocityLane::valueAtY (float y) const
{
    const auto lo = lanes::minOf (kind), hi = lanes::maxOf (kind);
    return juce::jlimit (lo, hi, lo + juce::roundToInt (proportionAtY (y) * (float) (hi - lo)));
}

float PianoRollVelocityLane::controllerValueAtY (float y) const
{
    const auto controller = lanes::controllerOf (kind);
    const auto lo = model::Pattern::minValue (controller), hi = model::Pattern::maxValue (controller);
    auto value = lo + proportionAtY (y) * (hi - lo);

    // The pitch wheel's rest is a line to snap to: a bend drawn back to
    // "nearly zero" would leave the note a few cents out. The dynamics'
    // 0 dB likewise.
    if (controller == model::Pattern::Controller::pitchBend && std::abs (value) < 0.04f)
        value = 0.0f;

    if (controller == model::Pattern::Controller::singDynamics && std::abs (value) < 0.75f)
        value = 0.0f;

    return model::Pattern::clampValue (controller, value);
}

float PianoRollVelocityLane::yForControllerValue (float value) const
{
    const auto controller = lanes::controllerOf (kind);
    const auto lo = model::Pattern::minValue (controller), hi = model::Pattern::maxValue (controller);
    return yForProportion ((value - lo) / (hi - lo));
}

bool PianoRollVelocityLane::isOverEditableBar (juce::Point<float> position) const
{
    for (const auto& note : roll.getNotes())
        if (roll.isVelocityEditable (note) && barSpan (note).contains (position.x))
            return true;

    return false;
}

bool PianoRollVelocityLane::isOverSelectedBar (juce::Point<float> position) const
{
    for (const auto& note : roll.getNotes())
        if (roll.isNoteSelected (note) && barSpan (note).contains (position.x))
            return true;

    return false;
}

bool PianoRollVelocityLane::startsGroupDrag (juce::Point<float> position) const
{
    return lanes::isPerNote (kind) && roll.getNumSelectedNotes() > 1 && isOverSelectedBar (position);
}

void PianoRollVelocityLane::setReadout (std::optional<juce::String> text)
{
    if (text != readout)
    {
        readout = std::move (text);
        repaint (0, 0, juce::jmax (1, (int) std::ceil (originX())), getHeight());
    }
}

void PianoRollVelocityLane::updateReadout (juce::Point<float> position)
{
    if (isInGutter (position))
    {
        setReadout (std::nullopt);
        return;
    }

    if (! lanes::isPerNote (kind))
    {
        // The value under the pen while drawing; the curve's own value at the
        // pointer's beat while just looking.
        if (dragging && ! erasing)
            setReadout (lanes::describe (kind, controllerValueAtY (position.y)));
        else
            setReadout (lanes::describe (kind, juce::jlimit (-1.0f, 1.0f,
                [&]
                {
                    const auto points = roll.getControllerPoints (lanes::controllerOf (kind));
                    const auto beat = roll.xToBeat (position.x + (float) scrollOffset);

                    if (points.empty() || beat < points.front().beat)
                        return model::Pattern::restingValue (lanes::controllerOf (kind));

                    for (size_t i = 1; i < points.size(); ++i)
                        if (beat < points[i].beat)
                        {
                            const auto& a = points[i - 1];
                            const auto& b = points[i];
                            const auto span = b.beat - a.beat;
                            return a.value + (b.value - a.value) * (span > 0.0 ? (float) ((beat - a.beat) / span) : 1.0f);
                        }

                    return points.back().value;
                }())));
        return;
    }

    // The bar under the pointer's value, or while dragging the value the
    // pointer is setting.
    if (dragging && ! groupDragging)
    {
        setReadout (lanes::describe (kind, valueAtY (position.y)));
        return;
    }

    for (const auto& note : roll.getNotes())
        if (barSpan (note).contains (position.x))
        {
            setReadout (lanes::describe (kind, lanes::valueOf (kind, note)));
            return;
        }

    setReadout (std::nullopt);
}

void PianoRollVelocityLane::paint (juce::Graphics& g)
{
    carve::perf::Scope perfProbe ("lane.paint");
    const auto width = (float) getWidth();
    const auto height = (float) getHeight();
    const auto origin = originX();

    g.fillAll (juce::Colour (0xff1f1f24));

    g.setColour (juce::Colour (0xff3a3a40));
    g.drawHorizontalLine (0, 0.0f, width);

    // Bar lines only: the lane is read against the grid above it rather than
    // on its own, and beat lines at this height would be more noise than help.
    const auto beatsPerBar = roll.getBeatsPerBar();
    const auto lengthBeats = roll.getLengthBeats();

    g.setColour (juce::Colour (0xff2f2f35));

    for (int bar = 0; (double) bar * beatsPerBar <= lengthBeats; ++bar)
    {
        const auto x = roll.beatToX ((double) bar * beatsPerBar) - (float) scrollOffset;

        if (x >= origin && x <= width)
            g.drawVerticalLine ((int) x, 1.0f, height);
    }

    g.setColour (juce::Colour (0xff3a3a40));
    g.fillRect (0.0f, barsBottom(), width, baselineHeight);

    // The centre line of a lane that goes both ways.
    if (lanes::isBipolar (kind))
    {
        const auto zero = lanes::isPerNote (kind)
                            ? yForProportion ((float) -lanes::minOf (kind)
                                              / (float) juce::jmax (1, lanes::maxOf (kind) - lanes::minOf (kind)))
                            : yForControllerValue (0.0f);
        g.setColour (juce::Colour (0xff34343b));
        g.drawHorizontalLine ((int) zero, juce::jmax (0.0f, origin), width);
    }

    if (lanes::isPerNote (kind))
        paintBars (g, origin);
    else
        paintCurve (g, origin);

    // Everything left of beat 0 sits over the roll's keyboard column, which
    // scrolls away with the content -- the same arrangement the ruler above
    // the roll uses, so the two edges move together. It says what the lane
    // shows (a click there picks another), and the value under the pointer.
    if (origin > 0.0f)
    {
        const auto gutter = juce::jmin (origin, width);

        g.setColour (juce::Colour (0xff232327));
        g.fillRect (0.0f, 1.0f, gutter, height - 1.0f);

        const auto text = juce::Rectangle<float> (2.0f, 0.0f, gutter - 6.0f, height);
        g.setFont (uiFont (fonts::small));
        g.setColour (juce::Colour (kinds.size() > 1 ? 0xffa0a0a8 : 0xff707078));
        g.drawText (lanes::shortLabelOf (kind) + (kinds.size() > 1 ? juce::String::fromUTF8 (" \xe2\x96\xbe") : juce::String()),
                    text.withTrimmedBottom (readout ? height / 2.0f : 0.0f), juce::Justification::centredRight, false);

        if (readout)
        {
            g.setColour (juce::Colour (0xffe0a24f));
            g.drawText (*readout, text.withTrimmedTop (height / 2.0f), juce::Justification::centredRight, false);
        }
    }
}

void PianoRollVelocityLane::paintBars (juce::Graphics& g, float origin)
{
    const auto width = (float) getWidth();

    for (const auto& note : roll.getNotes())
    {
        const auto bounds = barBounds (note);

        if (bounds.getRight() < origin || bounds.getX() > width)
            continue;

        // Dimmed when a selection rules the note out, because then a drag in
        // here will not touch it -- the lane says what it will do before it
        // does it.
        // Full strength whatever the value: the bar's height already says
        // the value here, and a washed-out bar would only be harder to grab.
        auto colour = noteColour;

        if (roll.isNoteSelected (note))
            colour = colour.brighter (0.4f);

        if (! roll.isVelocityEditable (note))
            colour = colour.withAlpha (0.25f);

        g.setColour (colour);
        g.fillRect (bounds);

        // A brighter cap, so a row of bars can be read as a shape rather than
        // as a block of colour -- on the end away from zero.
        const auto lo = lanes::minOf (kind);
        const bool below = lanes::isBipolar (kind) && lanes::valueOf (kind, note) < 0 && lo < 0;
        g.setColour (colour.brighter (0.5f));
        g.fillRect (below ? bounds.withTop (bounds.getBottom() - 1.5f) : bounds.withHeight (1.5f));
    }
}

void PianoRollVelocityLane::paintCurve (juce::Graphics& g, float origin)
{
    const auto controller = lanes::controllerOf (kind);
    const auto points = roll.getControllerPoints (controller);
    const auto width = (float) getWidth();
    const auto rest = yForControllerValue (model::Pattern::restingValue (controller));
    const auto endX = juce::jmin (width, roll.beatToX (roll.getLengthBeats()) - (float) scrollOffset);

    if (points.empty() || endX <= origin)
        return;

    auto xOf = [this] (double beat) { return roll.beatToX (beat) - (float) scrollOffset; };

    // The curve as drawn: a line through the points, held flat after the
    // last; nothing before the first, where the wheel is at rest.
    juce::Path line;
    line.startNewSubPath (xOf (points.front().beat), yForControllerValue (points.front().value));

    for (size_t i = 1; i < points.size(); ++i)
        line.lineTo (xOf (points[i].beat), yForControllerValue (points[i].value));

    line.lineTo (endX, yForControllerValue (points.back().value));

    juce::Path area (line);
    area.lineTo (endX, rest);
    area.lineTo (xOf (points.front().beat), rest);
    area.closeSubPath();

    g.saveState();
    g.reduceClipRegion (juce::Rectangle<int> ((int) juce::jmax (0.0f, origin), 0, getWidth(), getHeight()));

    g.setColour (noteColour.withAlpha (0.25f));
    g.fillPath (area);

    g.setColour (noteColour.brighter (0.3f));
    g.strokePath (line, juce::PathStrokeType (1.5f));

    g.restoreState();
}

void PianoRollVelocityLane::mouseMove (const juce::MouseEvent& e)
{
    if (isInGutter (e.position))
        setMouseCursor (kinds.size() > 1 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    else if (! lanes::isPerNote (kind))
        setMouseCursor (juce::MouseCursor::CrosshairCursor);
    else
        setMouseCursor (isOverEditableBar (e.position) ? juce::MouseCursor::UpDownResizeCursor
                                                       : juce::MouseCursor::NormalCursor);

    updateReadout (e.position);
}

void PianoRollVelocityLane::mouseExit (const juce::MouseEvent&)
{
    setReadout (std::nullopt);
}

void PianoRollVelocityLane::mouseDown (const juce::MouseEvent& e)
{
    if (isInGutter (e.position))
    {
        if (kinds.size() > 1)
            showKindMenu();

        return;
    }

    // The gesture starts anywhere in the lane rather than only on a bar: a
    // sweep across a phrase is usually begun just before the first note of it,
    // and an empty transaction costs nothing.
    roll.beginLaneGesture (kind);
    dragging = true;
    lastDragPosition = e.position;

    if (! lanes::isPerNote (kind))
    {
        erasing = selection::isEraseGesture (e.mods);
        applyStroke (e.position, e.position);
        updateReadout (e.position);
        return;
    }

    // A press on the selection's own bars moves the selection, and moves it
    // by nothing until the pointer does: the bars must not jump to wherever
    // in the lane the press happened to land.
    groupDragging = startsGroupDrag (e.position);
    groupDragOriginValue = valueAtY (e.position.y);

    if (! groupDragging)
        applySweep (e.position, e.position);

    updateReadout (e.position);
}

void PianoRollVelocityLane::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragging)
        return;

    if (! lanes::isPerNote (kind))
    {
        applyStroke (lastDragPosition, e.position);
        lastDragPosition = e.position;
        updateReadout (e.position);
        return;
    }

    if (groupDragging)
    {
        // How far the pointer has come in the lane's own steps, so the lane's
        // height means the same thing whether one note or a chord is dragged.
        roll.offsetSelectionLaneValue (valueAtY (e.position.y) - groupDragOriginValue);
        return;
    }

    applySweep (lastDragPosition, e.position);
    lastDragPosition = e.position;
    updateReadout (e.position);
}

void PianoRollVelocityLane::mouseUp (const juce::MouseEvent& e)
{
    dragging = false;
    groupDragging = false;
    erasing = false;
    updateReadout (e.position);
}

void PianoRollVelocityLane::applySweep (juce::Point<float> from, juce::Point<float> to)
{
    const auto left = juce::jmin (from.x, to.x);
    const auto right = juce::jmax (from.x, to.x);

    // Where the pointer was when it passed over a given x. Mouse events arrive
    // far apart during a fast drag, and giving every note the segment swept
    // the same value would flatten the ramp the user just drew.
    const auto yAt = [from, to] (float x)
    {
        if (std::abs (to.x - from.x) < 1.0f)
            return to.y;

        return from.y + (to.y - from.y) * juce::jlimit (0.0f, 1.0f, (x - from.x) / (to.x - from.x));
    };

    // Copied out before anything is written: each write calls the roll's own
    // listener back synchronously, and that may rewrite the selection.
    const auto notes = roll.getNotes();

    for (const auto& note : notes)
    {
        if (! roll.isVelocityEditable (note))
            continue;

        const auto span = barSpan (note);

        if (span.getEnd() < left || span.getStart() > right)
            continue;

        roll.setNoteLaneValue (note, valueAtY (yAt (span.getStart())));
    }
}

void PianoRollVelocityLane::applyStroke (juce::Point<float> from, juce::Point<float> to)
{
    const auto controller = lanes::controllerOf (kind);
    const auto fromBeat = roll.xToBeat (juce::jmax (from.x, originX()) + (float) scrollOffset);
    const auto toBeat = roll.xToBeat (juce::jmax (to.x, originX()) + (float) scrollOffset);

    if (erasing)
    {
        // A press alone rubs out a little either side of it, so a single
        // click on a point takes it.
        const auto reach = 3.0 / juce::jmax (1.0, roll.getPixelsPerBeat());
        roll.eraseControllerStroke (controller, juce::jmin (fromBeat, toBeat) - reach, juce::jmax (fromBeat, toBeat) + reach);
        return;
    }

    roll.drawControllerStroke (controller, fromBeat, controllerValueAtY (from.y), toBeat, controllerValueAtY (to.y));
}

} // namespace carve::app
