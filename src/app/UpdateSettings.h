#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TextFit.h"

namespace carve::app
{

// Settings > Updates: whether the app checks once a day for a newer version
// (UpdateFeed.h). The same answer the question at first launch takes; this
// is where it is changed afterwards. Check for Updates... in the menu works
// either way.
//
// Laid out as the sections above it are (GeneratorWindowSettings): a
// heading, the control, a line saying what it does. No engine: it draws alone
// in the playground, and SettingsComponent wires it to the settings file
// (updates::automaticKey). Not shown in a build that does not check
// (updates::available).
class UpdateSettings : public juce::Component
{
public:
    UpdateSettings (bool initiallyAutomatic, std::function<void (bool)> onAutomaticChangedCallback)
        : onAutomaticChanged (std::move (onAutomaticChangedCallback))
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, textColour);
        heading.setText (TRANS ("Updates"), juce::dontSendNotification);

        automaticToggle.setButtonText (TRANS ("Check for updates automatically"));
        automaticToggle.setColour (juce::ToggleButton::textColourId, textColour);
        automaticToggle.setToggleState (initiallyAutomatic, juce::dontSendNotification);
        automaticToggle.onClick = [this]
        {
            if (onAutomaticChanged)
                onAutomaticChanged (automaticToggle.getToggleState());
        };

        // What going online means here, since the app otherwise does only
        // for the sound library.
        hint.setFont (uiFont (fonts::small));
        hint.setColour (juce::Label::textColourId, dimTextColour);
        hint.setMinimumHorizontalScale (textFit::minimumScale);
        hint.setText (TRANS ("Once a day, from hashrock.github.io. Nothing about you is sent."),
                      juce::dontSendNotification);

        addAndMakeVisible (heading);
        addAndMakeVisible (automaticToggle);
        addAndMakeVisible (hint);

        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26 + 6 + 24;

    bool isAutomatic() const  { return automaticToggle.getToggleState(); }

    void resized() override
    {
        auto area = getLocalBounds();
        heading.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);
        automaticToggle.setBounds (area.removeFromTop (26));
        area.removeFromTop (6);
        hint.setBounds (area.removeFromTop (24));
    }

private:
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    std::function<void (bool)> onAutomaticChanged;

    juce::Label heading, hint;
    juce::ToggleButton automaticToggle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UpdateSettings)
};

} // namespace carve::app
