#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"

namespace carve::app
{

// The sizes the app draws text at, and -- the reason this header exists -- the
// floor under all of them.
//
// Every size used to be picked where it was drawn: 9pt for a graph's axis,
// 10pt for the piano roll's octave marks, 10.5pt for a meter's scale. Each was
// reasonable next to the pixels around it, and the app as a whole came out
// unreadable, because "as small as this box allows" applied twenty times is a
// design nobody chose. So a size is asked for through uiFont(), which will not
// go under the floor, and a box too small for the floor is the box that has to
// give.
namespace fonts
{
    // 13, not 12. Most of the app was already drawing at 12, so a floor there
    // would have raised a handful of axis labels by a pixel and left every
    // name, value and readout exactly as it was -- a change that measures but
    // does not show. The floor has to sit above where the app already was, or
    // it is not raising anything.
    constexpr float minimumHeight = 13.0f;

    // What the app actually distinguishes. Anything else is a component with a
    // reason, and it still gets the floor.
    constexpr float small = 13.0f;     // secondary text: units, hints, axis labels
    constexpr float normal = 14.0f;    // most text: names, values, readouts
    constexpr float title = 16.0f;     // the heading of a panel or a window

    // Every label in a generated editor (EditorRow) and the knob panels'
    // titles and header controls. It was 11px, which is small enough to have
    // to lean in for -- and a plugin editor is a wall of these, so the whole
    // panel read as fine print.
    constexpr float row = normal;
} // namespace fonts

// A font at this height or the minimum, whichever is larger.
inline juce::FontOptions uiFont (float height, int styleFlags = juce::Font::plain)
{
    return juce::FontOptions (juce::jmax (fonts::minimumHeight, height), styleFlags);
}

inline juce::Font atLeastMinimumHeight (juce::Font font)
{
    return font.getHeight() < fonts::minimumHeight ? font.withHeight (fonts::minimumHeight) : font;
}

//==============================================================================
// The other half of the floor: the text this app does not paint itself.
//
// A label, a combo box, a menu or a button asks its LookAndFeel how to draw
// its text, and JUCE's answer is derived from the widget's height -- so a
// short button gets small text no matter what this app would prefer. Clamping
// the handful of getters that return a font is what makes the minimum hold
// everywhere rather than only where uiFont() is called.
//
// Nothing else here is styled but the scroll bars' width on a touch screen:
// the rest is JUCE's default look, which is what the app was written against.
class CarveLookAndFeel : public juce::LookAndFeel_V4
{
public:
    juce::Font getLabelFont (juce::Label& label) override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getLabelFont (label));
    }

    juce::Font getComboBoxFont (juce::ComboBox& box) override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getComboBoxFont (box));
    }

    juce::Font getPopupMenuFont() override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getPopupMenuFont());
    }

    // A line of a walked menu that opens a submenu (showMenuForThisPlatform)
    // carries a marker as its shortcut text, and gets a chevron sized for
    // a finger at the right instead, where the desktop's small arrow goes.
    void drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                            bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcutKeyText, const juce::Drawable* icon,
                            const juce::Colour* textColour) override
    {
        if (! isTouchUi || isSeparator || shortcutKeyText != submenuMarker())
        {
            juce::LookAndFeel_V4::drawPopupMenuItem (g, area, isSeparator, isActive, isHighlighted, isTicked,
                                                     hasSubMenu, text, shortcutKeyText, icon, textColour);
            return;
        }

        constexpr float chevronWidth = 18.0f, chevronHeight = 16.0f, rightInset = 12.0f;
        const auto chevronRoom = juce::roundToInt (chevronWidth + rightInset);

        juce::LookAndFeel_V4::drawPopupMenuItem (g, area.withTrimmedRight (chevronRoom), false, isActive,
                                                 isHighlighted, isTicked, false, text, {}, icon, textColour);

        // The strip the item's own drawing left out, highlighted with it.
        const auto strip = area.reduced (0, 1).removeFromRight (chevronRoom).withTrimmedRight (1).toFloat();

        if (isHighlighted && isActive)
        {
            g.setColour (findColour (juce::PopupMenu::highlightedBackgroundColourId));
            g.fillRect (strip.withLeft (strip.getX() - 1.0f));
        }

        const auto ink = textColour != nullptr ? *textColour : findColour (juce::PopupMenu::textColourId);
        g.setColour ((isHighlighted && isActive) ? findColour (juce::PopupMenu::highlightedTextColourId)
                                                 : ink.withMultipliedAlpha (isActive ? 0.6f : 0.3f));
        drawMenuChevron (g, strip.withTrimmedRight (rightInset).withSizeKeepingCentre (chevronWidth, chevronHeight), true);
    }

    // A menu line a finger can pick out from the next: on a touch screen as
    // tall as a row of a list (TouchUi.h). Separators stay thin.
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override
    {
        juce::LookAndFeel_V4::getIdealPopupMenuItemSize (text, isSeparator, standardMenuItemHeight,
                                                         idealWidth, idealHeight);

        if (isTouchUi && ! isSeparator)
            idealHeight = juce::jmax (idealHeight, touchTarget::listRow);
    }

    juce::Font getTextButtonFont (juce::TextButton& button, int buttonHeight) override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getTextButtonFont (button, buttonHeight));
    }

    juce::Font getSliderPopupFont (juce::Slider& slider) override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getSliderPopupFont (slider));
    }

    juce::Font getTabButtonFont (juce::TabBarButton& button, float height) override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getTabButtonFont (button, height));
    }

    juce::Font getAlertWindowMessageFont() override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getAlertWindowMessageFont());
    }

    juce::Font getAlertWindowTitleFont() override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getAlertWindowTitleFont());
    }

    juce::Font getAlertWindowFont() override
    {
        return atLeastMinimumHeight (juce::LookAndFeel_V4::getAlertWindowFont());
    }

    // Every viewport, list and text box that does not set its own: on a
    // touch screen, wide enough for a finger (see touchScrollBarThickness).
    int getDefaultScrollbarWidth() override
    {
        return isTouchUi ? touchScrollBarThickness : juce::LookAndFeel_V4::getDefaultScrollbarWidth();
    }

    // On a touch screen the secondary windows stay above the main one (see
    // useSystemTitleBar), and an alert that did not would come up underneath
    // them: a "save changes?" box nobody could reach, modal, with a mixer on
    // top of its buttons that could not be closed either.
    juce::AlertWindow* createAlertWindow (const juce::String& title, const juce::String& message,
                                          const juce::String& button1, const juce::String& button2,
                                          const juce::String& button3, juce::MessageBoxIconType iconType,
                                          int numButtons, juce::Component* associatedComponent) override
    {
        auto* alert = juce::LookAndFeel_V4::createAlertWindow (title, message, button1, button2, button3,
                                                               iconType, numButtons, associatedComponent);

        // Not set here: JUCE sets it again after this returns, to whether the
        // system reports any always-on-top windows, which iOS never does. So
        // it is set when the box is shown.
        if (alert != nullptr)
            keepAboveOtherWindows (*alert);

        return alert;
    }

    // The close button of a window that draws its own title bar, which today
    // is every secondary window on the iPad. JUCE's is a dark red cross on a
    // dark bar, hard to find and harder to hit; this one is a bright cross
    // that fills red under the finger.
    juce::Button* createDocumentWindowButton (int buttonType) override
    {
        if (buttonType == juce::DocumentWindow::closeButton)
            return new CloseButton();

        return juce::LookAndFeel_V4::createDocumentWindowButton (buttonType);
    }

private:
    struct CloseButton : juce::Button
    {
        CloseButton() : juce::Button ("close") {}

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto red = juce::Colour (0xffff5f57);
            const auto bounds = getLocalBounds().toFloat();

            if (highlighted || down)
            {
                g.setColour (down ? red.darker (0.2f) : red);
                g.fillRect (bounds);
            }

            const auto side = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.38f;
            const auto cross = bounds.withSizeKeepingCentre (side, side);

            g.setColour (! isEnabled() ? juce::Colours::grey
                                       : (highlighted || down) ? juce::Colours::white : red);
            g.drawLine ({ cross.getTopLeft(), cross.getBottomRight() }, 2.2f);
            g.drawLine ({ cross.getTopRight(), cross.getBottomLeft() }, 2.2f);
        }
    };
};

} // namespace carve::app
