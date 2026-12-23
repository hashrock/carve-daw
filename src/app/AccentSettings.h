#pragma once

#include <array>
#include <functional>
#include <memory>
#include <utility>

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>

#include "AccentColour.h"
#include "Fonts.h"
#include "Localisation.h"
#include "TextFit.h"

namespace carve::app
{

// Settings > Accent colour: a row of colours to press, the default first, and
// Custom..., which opens a picker for any other. A colour that is not one of
// the row's gets a swatch of its own after them, so what is chosen always
// shows. Each change is reported as it is made, the picker's too, so the app
// recolours under the pointer.
//
// No engine: it draws alone in the playground, and SettingsComponent wires
// it to the app's settings file (accentSettingKey).
class AccentSettings : public juce::Component
{
public:
    AccentSettings (juce::Colour initial, std::function<void (juce::Colour)> onColourChangedCallback)
        : onColourChanged (std::move (onColourChangedCallback)), current (initial)
    {
        heading.setFont (uiFont (fonts::normal));
        heading.setColour (juce::Label::textColourId, juce::Colour (0xffd8d8dc));
        heading.setText (TRANS ("Accent colour"), juce::dontSendNotification);
        addAndMakeVisible (heading);

        for (size_t i = 0; i < swatches.size(); ++i)
        {
            auto& swatch = swatches[i];
            const auto name = i < presets.size() ? TRANS (presets[i].name) : TRANS ("Custom colour");
            swatch.setTitle (name);
            swatch.setTooltip (name);

            if (i < presets.size())
                swatch.colour = juce::Colour (presets[i].colour);

            swatch.onClick = [this, i] { choose (swatches[i].colour); };
            addAndMakeVisible (swatch);
        }

        customButton.setButtonText (TRANS ("Custom..."));
        customButton.onClick = [this] { showPicker(); };
        addAndMakeVisible (customButton);

        updateSwatches();
        setSize (400, preferredHeight);
    }

    static constexpr int preferredHeight = 18 + 4 + 26;

    juce::Colour getColour() const  { return current; }

    void resized() override
    {
        auto area = getLocalBounds();
        heading.setBounds (area.removeFromTop (18));
        area.removeFromTop (4);

        auto row = area.removeFromTop (26);

        for (auto& swatch : swatches)
            if (swatch.isVisible())
                swatch.setBounds (row.removeFromLeft (swatchWidth));

        row.removeFromLeft (8);
        customButton.setBounds (row.removeFromLeft (juce::jmin (row.getWidth(), textFit::widthFor (customButton, 90, row.getHeight()))));
    }

private:
    struct Preset
    {
        const char* name;
        juce::uint32 colour;
    };

    // As bright as one another, so each reads on the app's greys as the
    // default does.
    static constexpr std::array<Preset, 8> presets { {
        { NEEDS_TRANS ("Orange"), palette::defaultAccent },
        { NEEDS_TRANS ("Yellow"), 0xffd9c84f },
        { NEEDS_TRANS ("Green"), 0xff7fc46a },
        { NEEDS_TRANS ("Teal"), 0xff4fc4b4 },
        { NEEDS_TRANS ("Blue"), 0xff62a8ee },
        { NEEDS_TRANS ("Violet"), 0xffa890f2 },
        { NEEDS_TRANS ("Pink"), 0xffea80b0 },
        { NEEDS_TRANS ("Grey"), 0xffc4c4cc },
    } };

    static constexpr int swatchWidth = 32;

    // A disc of the colour, ringed while it is the one in use.
    struct Swatch : public juce::Button
    {
        Swatch() : juce::Button ({}) {}

        void paintButton (juce::Graphics& g, bool highlighted, bool) override
        {
            const auto disc = getLocalBounds().toFloat().withSizeKeepingCentre (18.0f, 18.0f);
            g.setColour (colour);
            g.fillEllipse (disc);

            // Seen even where the colour is the window's own.
            g.setColour (juce::Colour (palette::fieldEdge));
            g.drawEllipse (disc, 1.0f);

            if (getToggleState() || highlighted)
            {
                g.setColour (juce::Colour (palette::buttonText).withAlpha (getToggleState() ? 1.0f : 0.4f));
                g.drawEllipse (disc.expanded (3.0f), 1.5f);
            }
        }

        juce::Colour colour;
    };

    struct Picker : public juce::Component,
                    private juce::ChangeListener
    {
        explicit Picker (juce::Colour initial)
        {
            selector.setCurrentColour (initial, juce::dontSendNotification);
            selector.setColour (juce::ColourSelector::backgroundColourId, juce::Colour (0xff26262b));
            selector.addChangeListener (this);
            addAndMakeVisible (selector);
            setSize (240, 260);
        }

        ~Picker() override  { selector.removeChangeListener (this); }

        void resized() override  { selector.setBounds (getLocalBounds()); }

        void changeListenerCallback (juce::ChangeBroadcaster*) override
        {
            if (onChange)
                onChange (selector.getCurrentColour().withAlpha (1.0f));
        }

        std::function<void (juce::Colour)> onChange;

        juce::ColourSelector selector { juce::ColourSelector::showColourAtTop
                                        | juce::ColourSelector::editableColour
                                        | juce::ColourSelector::showColourspace };
    };

    void choose (juce::Colour colour)
    {
        if (colour == current)
            return;

        current = colour;
        updateSwatches();

        if (onColourChanged)
            onColourChanged (colour);
    }

    void updateSwatches()
    {
        bool isPreset = false;

        for (size_t i = 0; i < presets.size(); ++i)
        {
            const bool chosen = swatches[i].colour == current;
            swatches[i].setToggleState (chosen, juce::dontSendNotification);
            isPreset = isPreset || chosen;
        }

        auto& custom = swatches.back();
        custom.colour = current;
        custom.setToggleState (true, juce::dontSendNotification);
        custom.setVisible (! isPreset);
        custom.repaint();
        resized();
    }

    void showPicker()
    {
        auto picker = std::make_unique<Picker> (current);
        picker->onChange = [safe = juce::Component::SafePointer (this)] (juce::Colour colour)
        {
            if (safe != nullptr)
                safe->choose (colour);
        };

        juce::CallOutBox::launchAsynchronously (std::move (picker), customButton.getScreenBounds(), nullptr);
    }

    std::function<void (juce::Colour)> onColourChanged;
    juce::Colour current;

    juce::Label heading;
    std::array<Swatch, presets.size() + 1> swatches;   // the last is the custom one
    juce::TextButton customButton;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AccentSettings)
};

} // namespace carve::app
