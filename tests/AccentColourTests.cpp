// The accent the user picks (app/AccentColour.h): what is made from it, how
// it is kept in the settings file, and that what holds a copy of it follows.

#include <catch2/catch_test_macros.hpp>

#include "app/AccentColour.h"
#include "app/Fonts.h"

using namespace carve::app;

namespace
{
    // The accent is the process's: put back for the tests that follow.
    struct ScopedAccent
    {
        explicit ScopedAccent (juce::Colour colour)  { setAccent (colour); }
        ~ScopedAccent()  { setAccent (juce::Colour (palette::defaultAccent)); }
    };

    const juce::Colour blue { 0xff3060d0 }, navy { 0xff101840 };
}

TEST_CASE ("The accent is the app's orange until one is picked", "[accent]")
{
    CHECK (palette::accent() == juce::Colour (0xffe0a24f));
    CHECK (palette::strongAccent() == juce::Colour (0xffe08a3c));
    CHECK (palette::onAccent() == juce::Colour (0xff1c1c20));
    CHECK (palette::onStrongAccent() == juce::Colours::black);
}

TEST_CASE ("Ink on a dark accent is light", "[accent]")
{
    const juce::Colour dark { 0xff1c1c20 };
    CHECK (palette::inkOn (juce::Colours::white, dark) == dark);
    CHECK (palette::inkOn (juce::Colours::black, dark).getPerceivedBrightness() > 0.8f);
    CHECK (palette::inkOn (navy, dark).getPerceivedBrightness() > 0.8f);
}

TEST_CASE ("The accent survives the settings file", "[accent]")
{
    CHECK (accentFromSetting (accentSettingValue (blue)) == blue);
    CHECK (accentFromSetting (accentSettingValue (juce::Colours::black)) == juce::Colours::black);

    // Nothing is written for the default, and nothing readable is the default.
    const juce::Colour standard { palette::defaultAccent };
    CHECK (accentSettingValue (standard).isEmpty());

    for (const auto* value : { "", "3060d", "ff3060d0", "3060dz", "blue" })
        CHECK (accentFromSetting (value) == standard);
}

TEST_CASE ("Changing the accent reaches the copies widgets and look and feels keep", "[accent]")
{
    CarveLookAndFeel lookAndFeel;
    juce::TextButton followed, primary, demoted, released;
    const auto onColour = juce::TextButton::buttonOnColourId;
    const auto fill = juce::TextButton::buttonColourId;

    setAccentColour (followed, onColour, palette::accent);
    setButtonRole (primary, ButtonRole::primary);

    setButtonRole (demoted, ButtonRole::primary);
    setButtonRole (demoted, ButtonRole::normal);

    setAccentColour (released, onColour, palette::accent);
    clearAccentColour (released, onColour);
    released.setColour (onColour, juce::Colours::red);

    // One that has gone by the time it changes.
    {
        juce::TextButton gone;
        setAccentColour (gone, onColour, palette::accent);
    }

    const ScopedAccent scoped (navy);

    CHECK (followed.findColour (onColour) == navy);
    CHECK (primary.findColour (fill) == navy);
    CHECK (primary.findColour (juce::TextButton::textColourOffId) == palette::onAccent());
    CHECK (palette::onAccent() != juce::Colour (0xff1c1c20));
    CHECK_FALSE (demoted.isColourSpecified (fill));
    CHECK (released.findColour (onColour) == juce::Colours::red);
    CHECK (lookAndFeel.findColour (onColour) == navy);
    CHECK (lookAndFeel.findColour (juce::Slider::trackColourId) == navy);
}
