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
// PianoRollWindow.h) and the playlist's ClipActionBar below.

//==============================================================================
// One square of such a bar: a glyph, lit while the finger is on it. A handle
// reports how far the finger has gone since it came down, in screen pixels --
// the bar follows what it edits while that moves, so its own coordinates
// would slide out from under the finger. A tap button fires when the finger
// lifts still over it.
class ActionPad : public juce::Component
{
public:
    enum class Glyph { move, stretch, duplicate, remove, done, open };

    ActionPad (Glyph g, juce::Colour c) : glyph (g), colour (c)
    {
        // A handle held still before it is dragged is still a handle, and a
        // tap button held a moment is still a tap: the long press's right
        // click would end the one and fire the other twice.
        optOutOfLongPress (*this);
    }

    std::function<void()> onBegin, onEnd, onTap;
    std::function<void (juce::Point<float>)> onDrag;

    void mouseDown (const juce::MouseEvent& e) override
    {
        pressed = true;
        origin = e.getScreenPosition().toFloat();
        repaint();

        if (onBegin)
            onBegin();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (onDrag)
            onDrag (e.getScreenPosition().toFloat() - origin);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        pressed = false;
        repaint();

        if (onEnd)
            onEnd();

        if (onTap && getScreenBounds().contains (e.getScreenPosition()))
            onTap();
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
                p.startNewSubPath (r.getX(), r.getY() + 3.0f);       p.lineTo (r.getX(), r.getBottom() - 3.0f);
                p.startNewSubPath (r.getX() + 3.0f, c.y);            p.lineTo (r.getRight(), c.y);
                p.startNewSubPath (r.getRight() - 5.0f, c.y - 5.0f); p.lineTo (r.getRight(), c.y);
                p.lineTo (r.getRight() - 5.0f, c.y + 5.0f);
                break;

            case Glyph::duplicate:
                p.addRoundedRectangle (r.getX(), r.getY() + 5.0f, 12.0f, 12.0f, 2.0f);
                p.addRoundedRectangle (r.getX() + 6.0f, r.getY(), 12.0f, 12.0f, 2.0f);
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
    bool pressed = false;
    juce::Point<float> origin;
};

//==============================================================================
// The playlist's bar under the selected clips, on a touch screen: open the
// clip's pattern (or flipbook) in its editor, a handle that lengthens or
// shortens every selected clip as it is dragged sideways, duplicate, delete,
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
        deleteButton.onTap = [this] { if (onDelete) onDelete(); };
        doneButton.onTap = [this] { if (onDone) onDone(); };

        openButton.setTitle ("Open in editor");
        lengthHandle.setTitle ("Length");
        duplicateButton.setTitle ("Duplicate");
        deleteButton.setTitle ("Delete");
        doneButton.setTitle ("Deselect");

        for (auto* c : pads())
            addAndMakeVisible (*c);
    }

    std::function<void()> onOpen, onLengthBegin, onLengthEnd, onDuplicate, onDelete, onDone;
    std::function<void (float pixelsMoved)> onLengthDrag;

    // Only a single pattern or flipbook clip has an editor to open.
    void setCanOpen (bool canOpen)  { openButton.setEnabled (canOpen); }

    static constexpr int preferredHeight = 44;
    static constexpr int preferredWidth = 5 * 44 + 8;

    void resized() override
    {
        auto area = getLocalBounds().reduced (4, 3);
        const auto w = area.getWidth() / 5;

        for (auto* c : pads())
            c->setBounds (area.removeFromLeft (w));
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (juce::Colour (0xf0222226));
        g.fillRoundedRectangle (area, 8.0f);
        g.setColour (juce::Colour (0xff4a4a54));
        g.drawRoundedRectangle (area, 8.0f, 1.0f);
    }

private:
    std::array<ActionPad*, 5> pads()  { return { &openButton, &lengthHandle, &duplicateButton, &deleteButton, &doneButton }; }

    ActionPad openButton { ActionPad::Glyph::open, juce::Colour (0xffe8e8ee) };
    ActionPad lengthHandle { ActionPad::Glyph::stretch, juce::Colour (0xffe8e8ee) };
    ActionPad duplicateButton { ActionPad::Glyph::duplicate, juce::Colour (0xffe8e8ee) };
    ActionPad deleteButton { ActionPad::Glyph::remove, juce::Colour (0xffff8a80) };
    ActionPad doneButton { ActionPad::Glyph::done, juce::Colour (0xff8fd19e) };
};

//==============================================================================
// Two toolbar toggles for a touch screen, which has no keys to hold: the
// eraser latches Alt -- every drag erases what it sweeps, as an Alt-drag
// does -- and "add" latches Shift, so a tap adds an item to the selection or
// takes it out, and a drag rubber-bands (see SelectionModifiers.h). At most
// one is on. The editor passes its mouse events through withModifiers
// (TouchUi.h) with what these say. Neither is shown on the desktop.
class LatchedKeyButtons
{
public:
    LatchedKeyButtons()
    {
        erase.setTooltip ("Eraser: drag over items to delete them");
        add.setTooltip ("Add to selection: tap items to select several");
        erase.setTitle ("Eraser");
        add.setTitle ("Add to selection");

        for (auto* b : { &erase, &add })
        {
            b->setClickingTogglesState (true);
            b->setWantsKeyboardFocus (false);
            b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffe08a3c));
            b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
            b->onClick = [this, b]
            {
                if (b->getToggleState())
                    (b == &erase ? add : erase).setToggleState (false, juce::dontSendNotification);

                if (onChanged)
                    onChanged (getModifiers());
            };
        }

        erase.setConnectedEdges (juce::Button::ConnectedOnRight);
        add.setConnectedEdges (juce::Button::ConnectedOnLeft);
    }

    std::function<void (juce::ModifierKeys)> onChanged;

    juce::ModifierKeys getModifiers() const
    {
        return erase.getToggleState() ? juce::ModifierKeys (juce::ModifierKeys::altModifier)
             : add.getToggleState()   ? juce::ModifierKeys (juce::ModifierKeys::shiftModifier)
                                      : juce::ModifierKeys();
    }

    void addTo (juce::Component& parent)
    {
        parent.addChildComponent (erase);
        parent.addChildComponent (add);
        setVisible (true);
    }

    // Only ever shown on a touch screen.
    void setVisible (bool shouldShow)
    {
        erase.setVisible (isTouchUi && shouldShow);
        add.setVisible (isTouchUi && shouldShow);
    }

    bool isVisible() const  { return erase.isVisible(); }

    IconButton erase { "", Icon::eraser }, add { "", Icon::plus };
};

} // namespace carve::app
