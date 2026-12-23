#pragma once

#include <array>
#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconButton.h"
#include "LongPress.h"

namespace carve::app
{

// The floating bars a touch screen gets under what is selected, in place of
// right clicks and edge drags: the piano roll's NoteActionBar (see
// PianoRollWindow.h), and the playlist's ClipActionBar and PatternActionBar
// below.

//==============================================================================
// One square of such a bar: a glyph, lit while the finger is on it. A handle
// reports how far the finger has gone since it came down, in screen pixels --
// the bar follows what it edits while that moves, so its own coordinates
// would slide out from under the finger. A tap button fires when the finger
// lifts still over it.
class ActionPad : public juce::Component
{
public:
    enum class Glyph { move, stretch, duplicate, copy, cut, remove, done, open };

    // The colours every bar gives its pads, so the same action looks the
    // same under notes and under clips: plain edits light, delete red, the
    // tick that lets go of the selection green.
    static inline const juce::Colour editColour { 0xffe8e8ee };
    static inline const juce::Colour deleteColour { 0xffff8a80 };
    static inline const juce::Colour doneColour { 0xff8fd19e };

    ActionPad (Glyph g, juce::Colour c) : glyph (g), colour (c)
    {
        // A handle held still before it is dragged is still a handle, and a
        // tap button held a moment is still a tap: the long press's right
        // click would end the one and fire the other twice.
        optOutOfLongPress (*this);
    }

    std::function<void()> onBegin, onEnd, onTap;
    std::function<void (juce::Point<float>)> onDrag;

    // For a pad that is both a tap and a drag (duplicate: a tap lays the copy
    // after the selection, a drag carries it to where the finger goes). Called
    // once the finger has moved far enough to be a drag; with it set, onDrag
    // waits for it, and a press that became a drag is no longer a tap.
    std::function<void()> onDragStart;

    void mouseDown (const juce::MouseEvent& e) override
    {
        pressed = true;
        dragging = false;
        origin = e.getScreenPosition().toFloat();
        repaint();

        if (onBegin)
            onBegin();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        const auto moved = e.getScreenPosition().toFloat() - origin;
        constexpr float dragThreshold = 8.0f;   // a finger's wobble on a tap

        if (! dragging && moved.getDistanceFromOrigin() >= dragThreshold)
        {
            dragging = true;

            if (onDragStart)
                onDragStart();
        }

        if (onDrag && (dragging || onDragStart == nullptr))
            onDrag (moved);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        pressed = false;
        repaint();

        if (onEnd)
            onEnd();

        if (onTap && ! dragging && getScreenBounds().contains (e.getScreenPosition()))
            onTap();

        dragging = false;
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (2.0f);

        if (pressed)
        {
            g.setColour (juce::Colour (0xff3d4a5c));
            g.fillRoundedRectangle (area, 6.0f);
        }

        const auto r = area.withSizeKeepingCentre (18.0f, 18.0f);
        const auto c = r.getCentre();
        juce::Path p;

        switch (glyph)
        {
            case Glyph::move:
            {
                p.startNewSubPath (r.getX(), c.y);      p.lineTo (r.getRight(), c.y);
                p.startNewSubPath (c.x, r.getY());      p.lineTo (c.x, r.getBottom());

                auto head = [&p] (juce::Point<float> tip, juce::Point<float> back)
                {
                    const auto side = juce::Point<float> (back.y - tip.y, tip.x - back.x) * 0.8f;
                    p.startNewSubPath (back + side);
                    p.lineTo (tip);
                    p.lineTo (back - side);
                };

                head ({ r.getX(), c.y }, { r.getX() + 4.0f, c.y });
                head ({ r.getRight(), c.y }, { r.getRight() - 4.0f, c.y });
                head ({ c.x, r.getY() }, { c.x, r.getY() + 4.0f });
                head ({ c.x, r.getBottom() }, { c.x, r.getBottom() - 4.0f });
                break;
            }

            case Glyph::stretch:
                // An edge with an arrow off each side, as the resize cursor
                // a mouse gets on the same edge: drag it either way. A bar
                // with one arrow read as "to the start" or a tab.
                p.startNewSubPath (c.x, r.getY() + 1.0f);           p.lineTo (c.x, r.getBottom() - 1.0f);
                p.startNewSubPath (c.x - 3.5f, c.y);                p.lineTo (r.getX(), c.y);
                p.startNewSubPath (r.getX() + 4.0f, c.y - 4.0f);    p.lineTo (r.getX(), c.y);
                p.lineTo (r.getX() + 4.0f, c.y + 4.0f);
                p.startNewSubPath (c.x + 3.5f, c.y);                p.lineTo (r.getRight(), c.y);
                p.startNewSubPath (r.getRight() - 4.0f, c.y - 4.0f); p.lineTo (r.getRight(), c.y);
                p.lineTo (r.getRight() - 4.0f, c.y + 4.0f);
                break;

            case Glyph::duplicate:
                // Two squares and a plus in the front one: one more of these,
                // here. The plus is what tells it from copy beside it, which
                // is the same two sheets without one.
                p.addRoundedRectangle (r.getX(), r.getY() + 5.0f, 12.0f, 12.0f, 2.0f);
                p.addRoundedRectangle (r.getX() + 6.0f, r.getY(), 12.0f, 12.0f, 2.0f);
                p.startNewSubPath (r.getX() + 6.0f, r.getY() + 8.0f);   p.lineTo (r.getX() + 6.0f, r.getY() + 14.0f);
                p.startNewSubPath (r.getX() + 3.0f, r.getY() + 11.0f);  p.lineTo (r.getX() + 9.0f, r.getY() + 11.0f);
                break;

            case Glyph::copy:
                // Two sheets, taller than wide, the front one lined like a
                // page: onto the clipboard, to paste somewhere else.
                p.addRoundedRectangle (r.getX() + 2.0f, r.getY() + 4.0f, 10.0f, 14.0f, 1.5f);
                p.startNewSubPath (r.getX() + 6.0f, r.getY() + 1.0f);
                p.lineTo (r.getRight() - 2.0f, r.getY() + 1.0f);
                p.lineTo (r.getRight() - 2.0f, r.getBottom() - 4.0f);
                p.startNewSubPath (r.getX() + 4.5f, r.getY() + 9.0f);   p.lineTo (r.getX() + 9.5f, r.getY() + 9.0f);
                p.startNewSubPath (r.getX() + 4.5f, r.getY() + 12.5f);  p.lineTo (r.getX() + 9.5f, r.getY() + 12.5f);
                break;

            case Glyph::cut:
                // Scissors, blades up.
                p.addEllipse (r.getX() + 1.0f, r.getBottom() - 6.5f, 6.0f, 6.0f);
                p.addEllipse (r.getRight() - 7.0f, r.getBottom() - 6.5f, 6.0f, 6.0f);
                p.startNewSubPath (r.getX() + 6.0f, r.getBottom() - 5.5f);   p.lineTo (r.getRight() - 4.0f, r.getY() + 1.0f);
                p.startNewSubPath (r.getRight() - 6.0f, r.getBottom() - 5.5f); p.lineTo (r.getX() + 4.0f, r.getY() + 1.0f);
                break;

            case Glyph::remove:
                p.startNewSubPath (r.getX() + 2.0f, r.getY() + 2.0f);       p.lineTo (r.getRight() - 2.0f, r.getBottom() - 2.0f);
                p.startNewSubPath (r.getRight() - 2.0f, r.getY() + 2.0f);   p.lineTo (r.getX() + 2.0f, r.getBottom() - 2.0f);
                break;

            case Glyph::done:   // a tick: finished with these, let them go
                p.startNewSubPath (r.getX() + 1.0f, c.y + 1.0f);
                p.lineTo (r.getX() + 6.5f, r.getBottom() - 2.0f);
                p.lineTo (r.getRight() - 1.0f, r.getY() + 3.0f);
                break;

            case Glyph::open:   // a box with an arrow out of it: open this in its editor
                p.startNewSubPath (r.getX() + 8.0f, r.getY() + 2.0f);
                p.lineTo (r.getX() + 2.0f, r.getY() + 2.0f);
                p.lineTo (r.getX() + 2.0f, r.getBottom() - 2.0f);
                p.lineTo (r.getRight() - 2.0f, r.getBottom() - 2.0f);
                p.lineTo (r.getRight() - 2.0f, r.getY() + 10.0f);
                p.startNewSubPath (r.getX() + 8.0f, r.getY() + 10.0f);
                p.lineTo (r.getRight() - 1.0f, r.getY() + 1.0f);
                p.startNewSubPath (r.getRight() - 8.0f, r.getY() + 1.0f);
                p.lineTo (r.getRight() - 1.0f, r.getY() + 1.0f);
                p.lineTo (r.getRight() - 1.0f, r.getY() + 8.0f);
                break;
        }

        g.setColour (colour.withMultipliedAlpha (isEnabled() ? 1.0f : 0.3f));
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

private:
    Glyph glyph;
    juce::Colour colour;
    bool pressed = false, dragging = false;
    juce::Point<float> origin;
};

//==============================================================================
// What the bars share: the pads side by side, the last of them -- the tick --
// set apart from the delete before it by a gap with a hairline in it, so a
// finger reaching for one does not land on the other.
namespace actionbar
{
    constexpr int doneGap = 12;

    inline void layOut (juce::Rectangle<int> bounds, std::initializer_list<ActionPad*> pads)
    {
        auto area = bounds.reduced (4, 3);
        const auto w = (area.getWidth() - doneGap) / (int) pads.size();
        int i = 0;

        for (auto* pad : pads)
        {
            if (++i == (int) pads.size())
                area.removeFromLeft (doneGap);

            pad->setBounds (area.removeFromLeft (w));
        }
    }

    inline void paintBackground (juce::Graphics& g, juce::Rectangle<int> bounds, const ActionPad& done)
    {
        auto area = bounds.toFloat().reduced (0.5f);
        g.setColour (juce::Colour (0xf0222226));
        g.fillRoundedRectangle (area, 8.0f);
        g.setColour (juce::Colour (0xff4a4a54));
        g.drawRoundedRectangle (area, 8.0f, 1.0f);

        const auto x = (float) done.getX() - (float) doneGap * 0.5f;
        g.drawVerticalLine (juce::roundToInt (x), area.getY() + 9.0f, area.getBottom() - 9.0f);
    }
}

//==============================================================================
// The playlist's bar under the selected clips, on a touch screen: open the
// clip's pattern (or flipbook) in its editor, a handle that lengthens or
// shortens the clips as it is dragged sideways (a pattern clip's pattern
// itself, as the grip on its edge does), duplicate -- tapped, or dragged to
// carry the copy -- delete,
// and a tick that lets go of the selection. Moving needs no handle here: a
// clip is dragged by itself, as with a mouse. The playlist wires the
// callbacks; the bar only says what was asked.
class ClipActionBar : public juce::Component
{
public:
    ClipActionBar()
    {
        openButton.onTap = [this] { if (onOpen) onOpen(); };
        lengthHandle.onBegin = [this] { if (onLengthBegin) onLengthBegin(); };
        lengthHandle.onDrag = [this] (juce::Point<float> moved) { if (onLengthDrag) onLengthDrag (moved.x); };
        lengthHandle.onEnd = [this] { if (onLengthEnd) onLengthEnd(); };
        duplicateButton.onTap = [this] { if (onDuplicate) onDuplicate(); };
        duplicateButton.onDragStart = [this] { if (onDuplicateDragBegin) onDuplicateDragBegin(); };
        duplicateButton.onDrag = [this] (juce::Point<float> moved) { if (onDuplicateDrag) onDuplicateDrag (moved.x); };
        duplicateButton.onEnd = [this] { if (onDuplicateDragEnd) onDuplicateDragEnd(); };
        deleteButton.onTap = [this] { if (onDelete) onDelete(); };
        doneButton.onTap = [this] { if (onDone) onDone(); };

        openButton.setTitle (TRANS ("Open in editor"));
        lengthHandle.setTitle (TRANS ("Length"));
        duplicateButton.setTitle (TRANS ("Duplicate"));
        deleteButton.setTitle (TRANS ("Delete"));
        doneButton.setTitle (TRANS ("Deselect"));

        for (auto* c : pads())
            addAndMakeVisible (*c);
    }

    std::function<void()> onOpen, onLengthBegin, onLengthEnd, onDuplicate, onDelete, onDone;
    std::function<void (float pixelsMoved)> onLengthDrag;

    // Dragging the duplicate pad: copies stay where the clips were and the
    // clips follow the finger, as a ⌘-drag does with a mouse. End comes on
    // every release, dragged or not.
    std::function<void()> onDuplicateDragBegin, onDuplicateDragEnd;
    std::function<void (float pixelsMoved)> onDuplicateDrag;

    // Only a single pattern or flipbook clip has an editor to open.
    void setCanOpen (bool canOpen)  { openButton.setEnabled (canOpen); }

    static constexpr int preferredHeight = 44;
    static constexpr int preferredWidth = 5 * 44 + 8 + actionbar::doneGap;

    void resized() override
    {
        actionbar::layOut (getLocalBounds(), { &openButton, &lengthHandle, &duplicateButton, &deleteButton, &doneButton });
    }

    void paint (juce::Graphics& g) override
    {
        actionbar::paintBackground (g, getLocalBounds(), doneButton);
    }

private:
    std::array<ActionPad*, 5> pads()  { return { &openButton, &lengthHandle, &duplicateButton, &deleteButton, &doneButton }; }

    ActionPad openButton { ActionPad::Glyph::open, ActionPad::editColour };
    ActionPad lengthHandle { ActionPad::Glyph::stretch, ActionPad::editColour };
    ActionPad duplicateButton { ActionPad::Glyph::duplicate, ActionPad::editColour };
    ActionPad deleteButton { ActionPad::Glyph::remove, ActionPad::deleteColour };
    ActionPad doneButton { ActionPad::Glyph::done, ActionPad::doneColour };
};

//==============================================================================
// The Pattern mode's bar under the row just tapped, on a touch screen: open
// the pattern that row plays in the Piano Roll, and the tick that puts the
// bar away. The clip bar's own pads, so opening looks the same in both modes;
// nothing else of that bar applies here, where a row is not a clip to move,
// lengthen or delete.
class PatternActionBar : public juce::Component
{
public:
    PatternActionBar()
    {
        openButton.onTap = [this] { if (onOpen) onOpen(); };
        doneButton.onTap = [this] { if (onDone) onDone(); };

        openButton.setTitle (TRANS ("Open in editor"));
        doneButton.setTitle (TRANS ("Deselect"));

        addAndMakeVisible (openButton);
        addAndMakeVisible (doneButton);
    }

    std::function<void()> onOpen, onDone;

    static constexpr int preferredHeight = ClipActionBar::preferredHeight;
    static constexpr int preferredWidth = 2 * 44 + 8 + actionbar::doneGap;

    void resized() override
    {
        actionbar::layOut (getLocalBounds(), { &openButton, &doneButton });
    }

    void paint (juce::Graphics& g) override
    {
        actionbar::paintBackground (g, getLocalBounds(), doneButton);
    }

private:
    ActionPad openButton { ActionPad::Glyph::open, ActionPad::editColour };
    ActionPad doneButton { ActionPad::Glyph::done, ActionPad::doneColour };
};

//==============================================================================
// A toolbar toggle for a touch screen, which has no keys to hold: the eraser
// latches Alt, so every drag erases what it sweeps, as a right-drag does on
// the desktop (on a touch screen Alt is the eraser: SelectionModifiers.h). The
// editor passes its mouse events through withModifiers (TouchUi.h) with what
// it says. It is not shown on the desktop.
class LatchedKeyButtons
{
public:
    LatchedKeyButtons()
    {
        erase.setTooltip (TRANS ("Eraser: drag over items to delete them"));
        erase.setTitle (TRANS ("Eraser"));
        erase.setClickingTogglesState (true);
        erase.setWantsKeyboardFocus (false);
        setAccentColour (erase, juce::TextButton::buttonOnColourId, palette::strongAccent);
        setAccentColour (erase, juce::TextButton::textColourOnId, palette::onStrongAccent);
        erase.onClick = [this]
        {
            if (onChanged)
                onChanged (getModifiers());
        };
    }

    std::function<void (juce::ModifierKeys)> onChanged;

    juce::ModifierKeys getModifiers() const
    {
        return erase.getToggleState() ? juce::ModifierKeys (juce::ModifierKeys::altModifier)
                                      : juce::ModifierKeys();
    }

    void addTo (juce::Component& parent)
    {
        parent.addChildComponent (erase);
        setVisible (true);
    }

    // Only ever shown on a touch screen.
    void setVisible (bool shouldShow)
    {
        erase.setVisible (isTouchUi && shouldShow);
    }

    bool isVisible() const  { return erase.isVisible(); }

    IconButton erase { "", Icon::eraser };
};

} // namespace carve::app
