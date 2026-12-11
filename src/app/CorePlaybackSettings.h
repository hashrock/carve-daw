#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TextFit.h"

namespace carve::app
{

// The settings file's key for playing with carve-core (MainComponent reads
// it at launch, and CARVE_CORE_PLAYBACK=1 turns it on regardless).
inline constexpr const char* corePlaybackSettingKey = "corePlayback";

// Only a build with carve-core in it (CARVE_RUST_WAVETABLE) can offer it.
#ifdef CARVE_RUST_WAVETABLE
inline constexpr bool corePlaybackAvailable = true;
#else
inline constexpr bool corePlaybackAvailable = false;
#endif

// Settings > Experimental: carve-core plays the song in tracktion's place
// (sync::CorePlayback). Switched as it is clicked, playing or not: the
// position and the loop carry over.
//
// Laid out as the sections above it are (UpdateSettings): a heading, the
// control, a line saying what it costs. No engine: SettingsComponent wires
// it to the settings file and to MainComponent.
class CorePlaybackSettings : public juce::Component
{
public:
    CorePlaybackSettings (bool initiallyOn, std::function<void (bool)> onChangedCallback)
        : onChanged (std::move (onChangedCallback))
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, textColour);
        heading.setText (TRANS ("Experimental"), juce::dontSendNotification);

        toggle.setButtonText (TRANS ("Play songs with carve-core"));
        toggle.setColour (juce::ToggleButton::textColourId, textColour);
        toggle.setToggleState (initiallyOn, juce::dontSendNotification);
        toggle.onClick = [this]
        {
            if (onChanged)
                onChanged (toggle.getToggleState());
        };

        // What is not there yet, so a silent keyboard is not a surprise.
        hint.setFont (uiFont (fonts::small));
        hint.setColour (juce::Label::textColourId, dimTextColour);
        hint.setMinimumHorizontalScale (textFit::minimumScale);
        hint.setText (TRANS ("The new audio engine. While it is on, MIDI keyboards are not heard and cannot record."),
                      juce::dontSendNotification);

        addAndMakeVisible (heading);
        addAndMakeVisible (toggle);
        addAndMakeVisible (hint);

        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26 + 6 + 24;

    void setOn (bool on)  { toggle.setToggleState (on, juce::dontSendNotification); }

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
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    std::function<void (bool)> onChanged;

    juce::Label heading, hint;
    juce::ToggleButton toggle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CorePlaybackSettings)
};

} // namespace carve::app
