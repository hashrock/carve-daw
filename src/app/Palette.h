#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"

namespace carve::app
{

// The colours the shared controls are drawn in -- buttons, sliders, progress
// bars, scroll bars -- and the three rules they follow:
//
//   * A button is one of three kinds (ButtonRole below). Ordinary ones are a
//     neutral dark key with a faint edge; the one thing a window is for is
//     amber with dark ink and no edge; one that deletes is edged and lettered
//     in red. These used to come from JUCE's default scheme, a blue-green
//     grey nothing else in the app is drawn in, and three windows had each
//     picked their own colour for the button that mattered (blue, green).
//
//   * A switch that is on is amber with dark ink and no edge -- the look the
//     piano roll's tool strip and the play-mode glyphs already had -- whether
//     it is a word, a symbol or a glyph. Off, it is an ordinary button.
//
//   * Disabled is the whole control at disabledAlpha: edge, fill, ink and
//     tick alike. A button whose symbol greyed out but whose box did not
//     still looked like something to press.
//
// And a value is lit on the side that has been filled: a slider's track and a
// progress bar's bar are amber over a dark groove, as a knob's swept arc is.
// JUCE's default draws the filled side darker than the empty one.
//
// Amber is the accent as it starts: the user can pick another, so it is not
// among the constants here but in AccentColour.h.
namespace palette
{
    constexpr juce::uint32 danger = 0xffe0604f;       // a button that deletes

    constexpr juce::uint32 buttonFill = 0xff3a3a42;   // an ordinary button
    constexpr juce::uint32 buttonEdge = 0x24ffffff;   // ...and its edge
    constexpr juce::uint32 buttonText = 0xffe8e8ec;

    constexpr juce::uint32 field = 0xff1c1c20;        // a box a value is typed or picked in
    constexpr juce::uint32 fieldEdge = 0x33ffffff;

    constexpr juce::uint32 groove = 0xff16161a;       // the unfilled side of a slider or bar
    constexpr juce::uint32 thumb = 0xffe8e8ec;        // a slider's cap

    constexpr juce::uint32 scrollThumb = 0x40ffffff;  // twice as opaque under the pointer

    constexpr float disabledAlpha = 0.4f;
} // namespace palette

//==============================================================================
enum class ButtonRole
{
    normal,       // most buttons
    primary,      // the one thing the window is for: Download, Use, Search in folder
    destructive   // removes something: Delete
};

namespace detail
{
    inline const juce::Identifier buttonRoleProperty { "carveButtonRole" };
}

inline ButtonRole buttonRoleOf (const juce::Button& button)
{
    return (ButtonRole) (int) button.getProperties().getWithDefault (detail::buttonRoleProperty,
                                                                     (int) ButtonRole::normal);
}

// Marks the button and gives it the role's colours. The colours are ordinary
// colour ids, so a button can still be recoloured afterwards; the role is what
// decides whether it gets an edge (CarveLookAndFeel::drawButtonBackground).
inline void setButtonRole (juce::Button& button, ButtonRole role)
{
    button.getProperties().set (detail::buttonRoleProperty, (int) role);

    clearAccentColour (button, juce::TextButton::buttonColourId);
    clearAccentColour (button, juce::TextButton::textColourOffId);

    switch (role)
    {
        case ButtonRole::primary:
            setAccentColour (button, juce::TextButton::buttonColourId, palette::accent);
            setAccentColour (button, juce::TextButton::textColourOffId, palette::onAccent);
            break;

        case ButtonRole::destructive:
            button.setColour (juce::TextButton::buttonColourId, juce::Colour (palette::buttonFill));
            button.setColour (juce::TextButton::textColourOffId, juce::Colour (palette::danger));
            break;

        case ButtonRole::normal:
            button.removeColour (juce::TextButton::buttonColourId);
            button.removeColour (juce::TextButton::textColourOffId);
            break;
    }

    button.repaint();
}

} // namespace carve::app
