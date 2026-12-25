#pragma once

#include <functional>

#include <juce_gui_extra/juce_gui_extra.h>

#include "Fonts.h"
#include "Localisation.h"

namespace carve::app
{

// A colour picker, shown in a call-out by the swatch it changes. Reports every
// change as it is made, so what is coloured changes under the pointer; the
// owner makes the whole picking one undo step.
class ColourPicker final : public juce::Component,
                           private juce::ChangeListener
{
public:
    // `originalColour`: what the swatch started as, which the button under the
    // picker goes back to.
    ColourPicker (juce::Colour current, juce::Colour originalColour) : original (originalColour)
    {
        selector.setCurrentColour (current, juce::dontSendNotification);
        selector.setColour (juce::ColourSelector::backgroundColourId, juce::Colour (0xff26262b));
        selector.addChangeListener (this);
        addAndMakeVisible (selector);

        resetButton.setButtonText (TRANS ("Original Colour"));
        resetButton.onClick = [this] { selector.setCurrentColour (original); };
        addAndMakeVisible (resetButton);

        setSize (240, 290);
    }

    ~ColourPicker() override  { selector.removeChangeListener (this); }

    std::function<void (juce::Colour)> onChange;

    void resized() override
    {
        auto area = getLocalBounds();
        resetButton.setBounds (area.removeFromBottom (28).reduced (8, 2));
        selector.setBounds (area);
    }

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        if (onChange)
            onChange (selector.getCurrentColour().withAlpha (1.0f));
    }

    juce::ColourSelector selector { juce::ColourSelector::showColourAtTop
                                    | juce::ColourSelector::editableColour
                                    | juce::ColourSelector::showColourspace };
    juce::TextButton resetButton;
    juce::Colour original;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ColourPicker)
};

// A plate of a colour, to press for another.
class ColourSwatch final : public juce::Button
{
public:
    ColourSwatch() : juce::Button ({}) {}

    void show (juce::Colour newColour)
    {
        shown = newColour;
        repaint();
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto plate = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (shown);
        g.fillRoundedRectangle (plate, 4.0f);
        g.setColour (juce::Colours::white.withAlpha (highlighted || down ? 0.6f : 0.3f));
        g.drawRoundedRectangle (plate, 4.0f, 1.0f);
        g.setColour (shown.getPerceivedBrightness() > 0.55f ? juce::Colours::black : juce::Colours::white);
        g.setFont (uiFont (fonts::normal));
        g.drawText (TRANS ("Choose a Colour..."), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour shown;
};

} // namespace carve::app
