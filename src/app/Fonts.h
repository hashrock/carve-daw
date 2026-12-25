#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "MenuLevel.h"
#include "MenuRise.h"
#include "Palette.h"
#include "PhoneScreen.h"
#include "TouchMetrics.h"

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
// Below the fonts, the shared controls' colours and states (Palette.h):
// buttons in three kinds, on as amber, disabled as the whole control faded,
// sliders and progress bars lit on the filled side, quiet scroll bars.
// Everything not named here is JUCE's default look.
class CarveLookAndFeel : public juce::LookAndFeel_V4,
                         private AccentListener
{
public:
    CarveLookAndFeel()
    {
        using juce::Colour;

        setColour (juce::TextButton::buttonColourId, Colour (palette::buttonFill));
        setColour (juce::TextButton::textColourOffId, Colour (palette::buttonText));

        // Combo boxes and typed-in values: a dark well with a faint edge,
        // rather than JUCE's blue-green box with a blue-grey one.
        setColour (juce::ComboBox::backgroundColourId, Colour (palette::field));
        setColour (juce::ComboBox::outlineColourId, Colour (palette::fieldEdge));
        setColour (juce::ComboBox::focusedOutlineColourId, Colour (palette::fieldEdge));
        setColour (juce::ComboBox::buttonColourId, Colour (palette::fieldEdge));
        setColour (juce::TextEditor::backgroundColourId, Colour (palette::field));
        setColour (juce::TextEditor::outlineColourId, Colour (palette::fieldEdge));

        setColour (juce::Slider::backgroundColourId, Colour (palette::groove));
        setColour (juce::Slider::thumbColourId, Colour (palette::thumb));
        setColour (juce::Slider::rotarySliderOutlineColourId, Colour (palette::groove));
        setColour (juce::Slider::textBoxBackgroundColourId, Colour (palette::field));
        setColour (juce::Slider::textBoxOutlineColourId, Colour (palette::fieldEdge));

        setColour (juce::ProgressBar::backgroundColourId, Colour (palette::groove));

        setColour (juce::ScrollBar::thumbColourId, Colour (palette::scrollThumb));

        setAccentColours();
        detail::accentListeners().add (this);

        // Every menu there is, the ones JUCE opens itself included.
        juce::PopupMenu::setOptimisedForTouch (isTouchUi);
    }

    ~CarveLookAndFeel() override  { detail::accentListeners().remove (this); }

    //==============================================================================
    // A button's box. Ordinary buttons get a faint edge; a switch that is on
    // and a primary button are a flat fill with none (the edge round an amber
    // fill is what made it look muddy); a destructive one is edged in red.
    void drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                               bool isHighlighted, bool isDown) override
    {
        constexpr float cornerSize = 6.0f;
        const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f, 0.5f);
        const auto alpha = button.isEnabled() ? 1.0f : palette::disabledAlpha;
        const auto role = buttonRoleOf (button);
        const bool filled = button.getToggleState() || role == ButtonRole::primary;

        auto fill = backgroundColour;

        if (button.isEnabled() && (isDown || isHighlighted))
            fill = fill.interpolatedWith (juce::Colours::white, isDown ? 0.16f : 0.07f);

        juce::Path box;
        box.addRoundedRectangle (bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                                 cornerSize, cornerSize,
                                 ! (button.isConnectedOnLeft() || button.isConnectedOnTop()),
                                 ! (button.isConnectedOnRight() || button.isConnectedOnTop()),
                                 ! (button.isConnectedOnLeft() || button.isConnectedOnBottom()),
                                 ! (button.isConnectedOnRight() || button.isConnectedOnBottom()));

        g.setColour (fill.withMultipliedAlpha (alpha));
        g.fillPath (box);

        if (filled)
        {
            // Connected neighbours still need a seam between them.
            if (button.isConnectedOnLeft() || button.isConnectedOnRight())
            {
                g.setColour (juce::Colours::black.withAlpha (0.35f * alpha));
                if (button.isConnectedOnLeft())
                    g.fillRect (bounds.withWidth (1.0f));
                if (button.isConnectedOnRight())
                    g.fillRect (bounds.withLeft (bounds.getRight() - 1.0f));
            }

            return;
        }

        const auto edge = role == ButtonRole::destructive ? juce::Colour (palette::danger).withAlpha (0.6f)
                                                          : juce::Colour (palette::buttonEdge);
        g.setColour (edge.withMultipliedAlpha (alpha));
        g.strokePath (box, juce::PathStrokeType (1.0f));
    }

    // JUCE's word on a button, faded as far as its box is when disabled.
    void drawButtonText (juce::Graphics& g, juce::TextButton& button, bool, bool) override
    {
        const auto font = getTextButtonFont (button, button.getHeight());
        g.setFont (font);
        g.setColour (button.findColour (button.getToggleState() ? juce::TextButton::textColourOnId
                                                                : juce::TextButton::textColourOffId)
                         .withMultipliedAlpha (button.isEnabled() ? 1.0f : palette::disabledAlpha));

        const int yIndent = juce::jmin (4, button.proportionOfHeight (0.3f));
        const int cornerSize = juce::jmin (button.getHeight(), button.getWidth()) / 2;
        const int fontHeight = juce::roundToInt (font.getHeight() * 0.6f);
        const int leftIndent = juce::jmin (fontHeight, 2 + cornerSize / (button.isConnectedOnLeft() ? 4 : 2));
        const int rightIndent = juce::jmin (fontHeight, 2 + cornerSize / (button.isConnectedOnRight() ? 4 : 2));
        const int textWidth = button.getWidth() - leftIndent - rightIndent;

        if (textWidth > 0)
            g.drawFittedText (button.getButtonText(), leftIndent, yIndent, textWidth,
                              button.getHeight() - yIndent * 2, juce::Justification::centred, 2);
    }

    // A check box. Disabled, its box and tick fade with its word: a white
    // tick beside a greyed-out LOOP read as a loop that was on.
    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool isHighlighted, bool isDown) override
    {
        if (button.isEnabled())
        {
            juce::LookAndFeel_V4::drawToggleButton (g, button, isHighlighted, isDown);
            return;
        }

        g.beginTransparencyLayer (palette::disabledAlpha);

        // Drawn as if enabled, then faded once as a whole -- JUCE's own
        // disabled text would otherwise be faded twice.
        const auto fontSize = juce::jmin (15.0f, (float) button.getHeight() * 0.75f);
        const auto tickWidth = fontSize * 1.1f;

        drawTickBox (g, button, 4.0f, ((float) button.getHeight() - tickWidth) * 0.5f, tickWidth, tickWidth,
                     button.getToggleState(), true, false, false);

        g.setColour (button.findColour (juce::ToggleButton::textColourId));
        g.setFont (fontSize);
        g.drawFittedText (button.getButtonText(),
                          button.getLocalBounds().withTrimmedLeft (juce::roundToInt (tickWidth) + 10).withTrimmedRight (2),
                          juce::Justification::centredLeft, 10);

        g.endTransparencyLayer();
    }

    // A slider or a combo box, faded as a whole when disabled, as a button is.
    // JUCE draws both the same either way.
    void drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                           float minSliderPos, float maxSliderPos, juce::Slider::SliderStyle style,
                           juce::Slider& slider) override
    {
        const bool faded = ! slider.isEnabled();

        if (faded)
            g.beginTransparencyLayer (palette::disabledAlpha);

        juce::LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos,
                                                style, slider);

        if (faded)
            g.endTransparencyLayer();
    }

    void drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown, int buttonX, int buttonY,
                       int buttonW, int buttonH, juce::ComboBox& box) override
    {
        const bool faded = ! box.isEnabled();

        if (faded)
            g.beginTransparencyLayer (palette::disabledAlpha);

        juce::LookAndFeel_V4::drawComboBox (g, width, height, isButtonDown, buttonX, buttonY, buttonW, buttonH, box);

        if (faded)
            g.endTransparencyLayer();
    }

    // A thin neutral bar that widens and brightens under the pointer,
    // rather than JUCE's bright blue one, which outshone what it scrolled
    // (and was the colour of the piano roll's pitch curve).
    void drawScrollbar (juce::Graphics& g, juce::ScrollBar& scrollbar, int x, int y, int width, int height,
                        bool isScrollbarVertical, int thumbStartPosition, int thumbSize, bool isMouseOver,
                        bool isMouseDown) override
    {
        if (thumbSize <= 0)
            return;

        const bool hot = isMouseOver || isMouseDown;
        const auto across = (float) (isScrollbarVertical ? width : height);
        const auto thickness = juce::jmax (3.0f, across * (hot ? 0.8f : 0.6f));

        juce::Rectangle<float> thumb;

        if (isScrollbarVertical)
            thumb = { (float) x + ((float) width - thickness) * 0.5f, (float) thumbStartPosition + 1.0f,
                      thickness, (float) thumbSize - 2.0f };
        else
            thumb = { (float) thumbStartPosition + 1.0f, (float) y + ((float) height - thickness) * 0.5f,
                      (float) thumbSize - 2.0f, thickness };

        const auto resting = scrollbar.findColour (juce::ScrollBar::thumbColourId);
        g.setColour (hot ? resting.withAlpha (juce::jmin (1.0f, resting.getFloatAlpha() * 2.0f)) : resting);
        g.fillRoundedRectangle (thumb, thickness * 0.5f);
    }

    // A bar filled in amber over a dark groove, with its words dark where
    // they sit on the amber and light where they sit on the groove.
    void drawProgressBar (juce::Graphics& g, juce::ProgressBar& bar, int width, int height, double progress,
                          const juce::String& textToShow) override
    {
        if (bar.getResolvedStyle() != juce::ProgressBar::Style::linear || progress < 0.0 || progress > 1.0)
        {
            juce::LookAndFeel_V4::drawProgressBar (g, bar, width, height, progress, textToShow);
            return;
        }

        const auto bounds = bar.getLocalBounds().toFloat();
        const auto radius = bounds.getHeight() * 0.5f;

        juce::Path groove;
        groove.addRoundedRectangle (bounds, radius);
        g.setColour (bar.findColour (juce::ProgressBar::backgroundColourId));
        g.fillPath (groove);

        const auto filled = bounds.withWidth (bounds.getWidth() * (float) progress);

        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (groove);
            g.setColour (bar.findColour (juce::ProgressBar::foregroundColourId));
            g.fillRoundedRectangle (filled, radius);
        }

        if (textToShow.isEmpty())
            return;

        g.setFont (uiFont ((float) height * 0.6f));

        {
            juce::Graphics::ScopedSaveState state (g);
            g.excludeClipRegion (filled.getSmallestIntegerContainer());
            g.setColour (juce::Colour (palette::buttonText));
            g.drawText (textToShow, 0, 0, width, height, juce::Justification::centred, false);
        }

        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (filled.getSmallestIntegerContainer());
            g.setColour (palette::onAccent());
            g.drawText (textToShow, 0, 0, width, height, juce::Justification::centred, false);
        }
    }

    //==============================================================================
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

    void preparePopupMenuWindow (juce::Component& menu) override
    {
        keepMenuAboveWindows (menu);

        if (isTouchUi)
            menurise::prepare (menu);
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

        // A long line is shortened rather than run off a phone's edge.
        if (phoneWindow() != nullptr)
            idealWidth = juce::jmin (idealWidth, phoneMenuWidth (phoneWindow()->getWidth()));
    }

    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu (juce::ComboBox& box, juce::Label& label) override
    {
        return menuOptions (juce::LookAndFeel_V4::getOptionsForComboBoxPopupMenu (box, label));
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

    // On a phone, without the symbol: it takes 80 of the width from the words.
    void drawAlertBox (juce::Graphics& g, juce::AlertWindow& alert, const juce::Rectangle<int>& textArea, juce::TextLayout& textLayout) override
    {
        if (! alert.getProperties().contains (alertFitsPhone))
        {
            juce::LookAndFeel_V4::drawAlertBox (g, alert, textArea, textLayout);
            return;
        }

        const auto box = alert.getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (alert.findColour (juce::AlertWindow::backgroundColourId));
        g.fillRoundedRectangle (box, 4.0f);
        g.setColour (alert.findColour (juce::AlertWindow::outlineColourId));
        g.drawRoundedRectangle (box, 4.0f, 2.0f);

        // Down to the buttons; centred, as a block, like them.
        textLayout.draw (g, box.withTop (30.0f).withSizeKeepingCentre (textLayout.getWidth(), box.getHeight()).withY (30.0f));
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

    // The same windows' title bar, with a title of a set size: JUCE sizes it
    // by the bar's height, and one as tall as a finger made it twice the size
    // of anything else in the window.
    void drawDocumentWindowTitleBar (juce::DocumentWindow& window, juce::Graphics& g, int width, int height,
                                     int titleX, int titleWidth, const juce::Image*, bool onLeft) override
    {
        g.fillAll (getCurrentColourScheme().getUIColour (ColourScheme::widgetBackground));
        g.setFont (uiFont (20.0f));
        g.setColour (getCurrentColourScheme().getUIColour (ColourScheme::defaultText));

        // Centred in the window where it fits beside the close button.
        const auto space = juce::Rectangle<int> (titleX, 0, titleWidth, height);
        const auto textWidth = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), window.getName()) + 2;
        const auto centred = juce::Rectangle<int> (width, height).withSizeKeepingCentre (juce::jmin (textWidth, titleWidth), height);
        g.drawText (window.getName(), onLeft ? space : centred.constrainedWithin (space),
                    juce::Justification::centredLeft, true);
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

private:
    void accentChanged() override  { setAccentColours(); }

    void setAccentColours()
    {
        setColour (juce::TextButton::buttonOnColourId, palette::accent());
        setColour (juce::TextButton::textColourOnId, palette::onAccent());
        setColour (juce::TextEditor::focusedOutlineColourId, palette::accent().withAlpha (0.6f));
        setColour (juce::Slider::trackColourId, palette::accent());
        setColour (juce::Slider::rotarySliderFillColourId, palette::accent());
        setColour (juce::ProgressBar::foregroundColourId, palette::accent());
    }
};

} // namespace carve::app
