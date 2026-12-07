#pragma once

#include <functional>
#include <optional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "model/SongModel.h"
#include "NoteLanes.h"

namespace carve::app
{

class PianoRollComponent;

// The lane drawn under the roll. By default the notes' velocities, one bar
// per note, standing where the note does and as tall as its velocity; its
// gutter (the strip over the roll's keyboard, labelled with what it shows)
// opens a menu of what else it can show for this generator -- another value
// per note (a break's tune, roll and buzz, a bass's slide out), drawn and
// edited the same way, or a controller curve (the pitch wheel, the mod
// wheel) drawn as a line across the pattern.
//
// Like the ruler it is a sibling of the roll's Viewport rather than a strip
// inside the roll, so it stays put while the roll scrolls through the
// pitches, and it lines up with the grid by drawing in the roll's own
// coordinates shifted by the viewport's horizontal scroll offset.
//
// Bars: dragging writes values. A drag begun on the bar of one of several
// selected notes moves all of them by the same amount; any other drag sets
// whatever it sweeps to the pointer's height.
//
// Curves: dragging draws the curve where the pointer goes, replacing what it
// had there; a right-drag (or an alt-drag) rubs it out.
//
// Only the geometry is worked out here -- which notes are fair game, and the
// model writes themselves, belong to the roll.
class PianoRollVelocityLane : public juce::Component
{
public:
    explicit PianoRollVelocityLane (PianoRollComponent& rollToEdit);

    static constexpr int preferredHeight = 64;

    // x coordinate of the roll that sits at this component's left edge
    void setScrollOffset (int offsetX);

    // What the menu offers (lanes::kindsFor the generator). Showing a kind
    // that is no longer offered falls back to velocity.
    void setKinds (std::vector<lanes::Kind>);
    lanes::Kind getKind() const  { return kind; }
    void setKind (lanes::Kind);

    // Fired when the menu changes what is shown, so it can be remembered.
    std::function<void (lanes::Kind)> onKindChanged;

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    // Height of the bars' area: the rest is the baseline strip along the
    // bottom, which keeps a velocity-1 bar visible instead of nothing.
    static constexpr float topMargin = 4.0f;
    static constexpr float baselineHeight = 3.0f;

    // Narrow enough to sit inside a 1/32 note at the default zoom, wide
    // enough to stay grabbable when the roll is zoomed right out.
    static constexpr float minBarWidth = 3.0f;

    float barsTop() const     { return topMargin; }
    float barsBottom() const  { return (float) getHeight() - baselineHeight; }

    // Where beat 0 is; left of it is the gutter, over the roll's keyboard.
    float originX() const;
    bool isInGutter (juce::Point<float>) const;
    void showKindMenu();

    // Horizontal reach of a note's bar. Hit-testing uses this alone and
    // ignores the pointer's height: a bar for a quiet note is only a few
    // pixels tall, and having to hit it would make the lane unusable exactly
    // where it is most wanted.
    juce::Range<float> barSpan (const model::Note&) const;
    juce::Rectangle<float> barBounds (const model::Note&) const;

    // The lane's height as a per-note step (lanes::minOf..maxOf), and as a
    // controller value, and back.
    float yForProportion (float proportion) const;
    float proportionAtY (float y) const;
    int valueAtY (float y) const;
    float controllerValueAtY (float y) const;
    float yForControllerValue (float value) const;

    bool isOverEditableBar (juce::Point<float>) const;
    bool isOverSelectedBar (juce::Point<float>) const;

    // Whether a press here starts a group move of the selection rather than a
    // sweep: on a selected note's bar, with more than one note selected. A
    // single selected note is still set to the pointer's height, because that
    // is where the bar is dragged *to* rather than *by*.
    bool startsGroupDrag (juce::Point<float>) const;

    // Applies the pointer's value to every editable note the drag swept,
    // interpolated across the sweep so a diagonal drag draws a ramp rather
    // than flattening everything it passed to the last value.
    void applySweep (juce::Point<float> from, juce::Point<float> to);

    // The same for a curve: the pen's line from one position to the next.
    void applyStroke (juce::Point<float> from, juce::Point<float> to);

    void paintBars (juce::Graphics&, float origin);
    void paintCurve (juce::Graphics&, float origin);

    PianoRollComponent& roll;
    int scrollOffset = 0;
    std::vector<lanes::Kind> kinds { lanes::Kind::velocity };
    lanes::Kind kind = lanes::Kind::velocity;

    bool dragging = false;
    bool erasing = false;
    juce::Point<float> lastDragPosition;

    // What the pointer is over or doing, for the gutter's readout.
    std::optional<juce::String> readout;
    void setReadout (std::optional<juce::String>);
    void updateReadout (juce::Point<float>);

    // Group move: the value the pointer stood at when it pressed, which the
    // selection's change is measured from on every drag event.
    bool groupDragging = false;
    int groupDragOriginValue = 0;
};

} // namespace carve::app
