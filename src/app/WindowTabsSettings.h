#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TextFit.h"

namespace carve::app
{

// Off unless the user turns it on: the windows float.
inline constexpr const char* windowsInTabsSettingKey = "windowsInTabs";

// Settings > Windows, on an iPad: whether the mixer, export and the rest
// float over the song, or go under a row of tabs in the playlist's place
// (WindowTabs). A phone has only the tabs, and the desktop has windows of its
// own, so neither shows this.
//
// Laid out as the sections beside it are (GeneratorWindowSettings), and like
// that one it takes effect at once: the main window listens to the file.
class WindowTabsSettings : public juce::Component
{
public:
    WindowTabsSettings (bool initiallyInTabs, std::function<void (bool)> onChangedCallback)
        : onChanged (std::move (onChangedCallback))
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8dc));
        heading.setText (TRANS ("Windows"), juce::dontSendNotification);

        toggle.setButtonText (TRANS ("Open windows in tabs"));
        toggle.setColour (juce::ToggleButton::textColourId, juce::Colour (0xffd8d8dc));
        toggle.setToggleState (initiallyInTabs, juce::dontSendNotification);
        toggle.onClick = [this]
        {
            updateHint();

            if (onChanged)
                onChanged (toggle.getToggleState());
        };

        hint.setFont (uiFont (fonts::small));
        hint.setColour (juce::Label::textColourId, juce::Colour (0xff9a9aa4));
        hint.setMinimumHorizontalScale (textFit::minimumScale);

        addAndMakeVisible (heading);
        addAndMakeVisible (toggle);
        addAndMakeVisible (hint);

        updateHint();
        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26 + 6 + 24;

    void resized() override
    {
        auto area = getLocalBounds();
        heading.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);
        toggle.setBounds (area.removeFromTop (26));
        area.removeFromTop (6);
        hint.setBounds (area.removeFromTop (24));
    }

private:
    void updateHint()
    {
        hint.setText (toggle.getToggleState() ? TRANS ("One at a time in the Playlist's place, with a row of tabs at the top.")
                                              : TRANS ("They float over the song."),
                      juce::dontSendNotification);
    }

    std::function<void (bool)> onChanged;

    juce::Label heading, hint;
    juce::ToggleButton toggle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WindowTabsSettings)
};

} // namespace carve::app
