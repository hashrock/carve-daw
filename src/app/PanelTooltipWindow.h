#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app
{

// Serves tooltips for one panel's own controls only -- a file's full path, an
// effect's name cut short -- where 210 pixels never fit them. The app has no
// tooltip window of its own, and a general one here would start showing
// tips on every button that has ever been given one.
class PanelTooltipWindow : public juce::TooltipWindow
{
public:
    explicit PanelTooltipWindow (juce::Component& owner) : panel (owner) {}

    juce::String getTipFor (juce::Component& c) override
    {
        return panel.isParentOf (&c) ? juce::TooltipWindow::getTipFor (c) : juce::String();
    }

private:
    juce::Component& panel;
};

} // namespace carve::app
