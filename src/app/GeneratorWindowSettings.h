#pragma once

#include <functional>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "TextFit.h"

namespace carve::app
{

// Settings > Generator window: whether the window shows the instrument and
// the piano roll together, one above the other (see GeneratorSplit.h), or
// one at a time behind its Inst / Piano Roll tabs.
//
// Laid out as the language section above it is (LanguageSettings): a
// heading, the control, a line under it. Takes effect at once -- the open
// Generator window listens to the settings file -- so there is no restart
// line, only what the choice means.
//
// No engine: it draws alone in the playground, and SettingsComponent wires
// it to the engine's settings file (generatorSplitSettingKey).
class GeneratorWindowSettings : public juce::Component
{
public:
    GeneratorWindowSettings (bool initiallySplit, std::function<void (bool)> onSplitChangedCallback)
        : onSplitChanged (std::move (onSplitChangedCallback))
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, textColour);
        heading.setText (TRANS ("Generator window"), juce::dontSendNotification);

        splitToggle.setButtonText (TRANS ("Show the instrument and the Piano Roll together"));
        splitToggle.setColour (juce::ToggleButton::textColourId, textColour);
        splitToggle.setToggleState (initiallySplit, juce::dontSendNotification);
        splitToggle.onClick = [this]
        {
            updateHint();

            if (onSplitChanged)
                onSplitChanged (splitToggle.getToggleState());
        };

        hint.setFont (uiFont (fonts::small));
        hint.setColour (juce::Label::textColourId, dimTextColour);
        hint.setMinimumHorizontalScale (textFit::minimumScale);

        addAndMakeVisible (heading);
        addAndMakeVisible (splitToggle);
        addAndMakeVisible (hint);

        updateHint();
        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26 + 6 + 24;

    bool isSplit() const  { return splitToggle.getToggleState(); }

    void resized() override
    {
        auto area = getLocalBounds();
        heading.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);
        splitToggle.setBounds (area.removeFromTop (26));
        area.removeFromTop (6);
        hint.setBounds (area.removeFromTop (24));
    }

private:
    const juce::Colour textColour { 0xffd8d8dc };
    const juce::Colour dimTextColour { 0xff9a9aa4 };

    void updateHint()
    {
        hint.setText (isSplit() ? TRANS ("The instrument above, the Piano Roll below. Drag the line between them to resize.")
                                : TRANS ("One at a time, behind the Inst and Piano Roll tabs."),
                      juce::dontSendNotification);
    }

    std::function<void (bool)> onSplitChanged;

    juce::Label heading, hint;
    juce::ToggleButton splitToggle;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GeneratorWindowSettings)
};

} // namespace carve::app
