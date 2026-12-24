#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "app/Fonts.h"

namespace carve::playground
{

// Where an open window goes on a touch screen, in a story of the main window.
// The real ones are windows of the desktop's, which a snapshot cannot hold.
struct WindowPlace : juce::Component
{
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff26262c));
        g.setColour (juce::Colour (0xff9a9aa4));
        g.setFont (app::uiFont (app::fonts::normal));
        g.drawText ("(the open window)", getLocalBounds(), juce::Justification::centred);
    }
};

} // namespace carve::playground
