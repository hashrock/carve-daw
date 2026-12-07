#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Palette.h"
#include "TouchUi.h"

namespace carve::app
{

// A line of text that appears over the bottom of the window for a few seconds
// and goes away by itself: what a shortcut says when it had nothing to act on
// (\ with no reference track, Capture with nothing played, a paste with an
// empty clipboard). Those used to do nothing at all, and nothing happening
// reads as the key not working.
//
// Not the help bar, which describes what works right now and is not there at
// all on a touch screen; this is about what just happened, on every device.
// It takes no clicks unless it carries a button (an offer to fix what it is
// about, like opening the settings), so it never gets in the way of the view
// under it.
class TransientMessage : public juce::Component,
                         private juce::Timer
{
public:
    TransientMessage()
    {
        setInterceptsMouseClicks (false, true);
        addChildComponent (actionButton);
        setButtonRole (actionButton, ButtonRole::primary);
        actionButton.onClick = [this]
        {
            auto action = std::move (onAction);
            hide();

            if (action)
                action();
        };
    }

    // Shows text, replacing whatever was showing, for long enough to read it:
    // a little longer with a button, which takes a decision as well.
    void show (const juce::String& newText, const juce::String& buttonText = {},
               std::function<void()> buttonAction = {})
    {
        text = newText;
        onAction = std::move (buttonAction);
        actionButton.setButtonText (buttonText);
        actionButton.setVisible (buttonText.isNotEmpty());
        setInterceptsMouseClicks (false, actionButton.isVisible());

        layOut();
        setVisible (true);
        toFront (false);
        repaint();
        startTimer (actionButton.isVisible() ? 8000 : 3500);

        if (auto* handler = getAccessibilityHandler())
            handler->postAnnouncement (text, juce::AccessibilityHandler::AnnouncementPriority::medium);
    }

    void hide()
    {
        stopTimer();
        setVisible (false);
        onAction = nullptr;
    }

    // Where to sit: centred along the bottom of `area`, the parent's space
    // above whatever bar is at the bottom.
    void setArea (juce::Rectangle<int> area)
    {
        parentArea = area;
        layOut();
    }

    void paint (juce::Graphics& g) override
    {
        const auto box = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (juce::Colour (0xf02a2a30));
        g.fillRoundedRectangle (box, 6.0f);
        g.setColour (juce::Colour (palette::buttonEdge));
        g.drawRoundedRectangle (box, 6.0f, 1.0f);

        auto textArea = getLocalBounds().reduced (padding, 0);

        if (actionButton.isVisible())
            textArea.removeFromRight (actionButton.getWidth() + padding);

        g.setColour (juce::Colour (palette::buttonText));
        g.setFont (uiFont (fonts::normal));
        g.drawFittedText (text, textArea, juce::Justification::centredLeft, 2, 1.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (padding, 0);
        const auto buttonWidth = actionButton.getBestWidthForHeight (buttonHeight) + 16;
        actionButton.setBounds (area.removeFromRight (buttonWidth).withSizeKeepingCentre (buttonWidth, buttonHeight));
    }

private:
    static constexpr int padding = 12;
    static constexpr int buttonHeight = forTouch (24, touchTarget::button);

    void timerCallback() override  { hide(); }

    void layOut()
    {
        if (parentArea.isEmpty())
            return;

        const auto font = juce::Font (uiFont (fonts::normal));
        auto width = juce::GlyphArrangement::getStringWidthInt (font, text) + 2 * padding;

        if (actionButton.isVisible())
            width += actionButton.getBestWidthForHeight (buttonHeight) + 16 + padding;

        width = juce::jmin (width, parentArea.getWidth() - 24);
        const auto height = forTouch (34, touchTarget::button + 12);

        setBounds (juce::Rectangle<int> (width, height)
                       .withCentre ({ parentArea.getCentreX(), parentArea.getBottom() - 12 - height / 2 }));
    }

    juce::String text;
    juce::Rectangle<int> parentArea;
    juce::TextButton actionButton;
    std::function<void()> onAction;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransientMessage)
};

} // namespace carve::app
