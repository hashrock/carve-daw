#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// Return and Home go back to the start of the song (MainComponent::
// handleGlobalKey), which hears a key only when nothing between it and the
// focus takes it first. These are the two that did.

// A button that leaves Return to the window once it has been clicked. A click
// gives a JUCE button the focus, and a focused one takes Return as another
// click: Mixer, then Return, opened the mixer again. The click still takes the
// focus, since that is what ends typing in a field beside it, and a button
// reached with Tab is still pressed with Return.
template <typename ButtonType>
class LeavesReturn : public ButtonType
{
public:
    using ButtonType::ButtonType;

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (clicked && key.isKeyCode (juce::KeyPress::returnKey))
            return false;

        return ButtonType::keyPressed (key);
    }

protected:
    void mouseDown (const juce::MouseEvent& e) override
    {
        clicked = true;
        ButtonType::mouseDown (e);
    }

    // Only Tab: a window that comes back to the front gives the focus back to
    // the button that had it, which is no reason to forget the click.
    void focusGained (juce::Component::FocusChangeType cause) override
    {
        if (cause == juce::Component::focusChangedByTabKey)
            clicked = false;

        ButtonType::focusGained (cause);
    }

private:
    bool clicked = false;
};

// A viewport that leaves Home to the window, rather than scrolling to its top.
struct LeavesHomeViewport : juce::Viewport
{
    bool keyPressed (const juce::KeyPress& key) override
    {
        return key != juce::KeyPress (juce::KeyPress::homeKey) && juce::Viewport::keyPressed (key);
    }
};

} // namespace carve::app
