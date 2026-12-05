#pragma once

#include <cmath>

#include <juce_gui_basics/juce_gui_basics.h>

namespace carve::app::textFit
{

// How far a label's or a button's text may be squeezed sideways before it
// reads as squashed. JUCE's own default is 0.7, which a line of Japanese --
// every character the same width, nothing to hide the squeeze in -- shows
// plainly. A layout that gives a word less room than this asks for widens it
// (widthFor below) rather than squeezing it further.
inline constexpr float minimumScale = 0.9f;

// The width to lay a header or a button out at: the one it was given, or,
// when its text (a translation, as a rule) would not fit inside that even
// squeezed to minimumScale, as wide as the text needs -- so it is neither cut
// short nor squashed. The English fits the widths given, so it lays out
// exactly as it did.
inline int widthFor (const juce::String& text, const juce::Font& font, int width, int padding,
                     float minimumHorizontalScale = minimumScale)
{
    const auto textWidth = juce::GlyphArrangement::getStringWidth (font, text);

    if (textWidth * minimumHorizontalScale + (float) padding <= (float) width)
        return width;

    return (int) std::ceil (textWidth) + padding;
}

// A label's own minimum scale counts when it asks for less squeezing than
// minimumScale (1.0: none at all), never for more.
inline int widthFor (const juce::Label& label, int width)
{
    return widthFor (label.getText(), label.getFont(), width, label.getBorderSize().getLeftAndRight(),
                     juce::jmax (minimumScale, label.getMinimumHorizontalScale()));
}

inline int widthFor (juce::TextButton& button, int width, int height)
{
    // LookAndFeel_V2::drawButtonText's indents: at most 0.6 of the font's height a side.
    const auto font = button.getLookAndFeel().getTextButtonFont (button, height);
    return widthFor (button.getButtonText(), font, width, 2 * juce::roundToInt (font.getHeight() * 0.6f));
}

} // namespace carve::app::textFit
