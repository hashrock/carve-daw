#pragma once

#include <array>
#include <cmath>
#include <functional>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Palette.h"
#include "TouchUi.h"

namespace carve::app
{

// What the playlist says while there is nothing in it, in the empty space
// under its rows. The app opens on an empty song, and an empty grid with a
// "+ Generator" button in the corner did not say where to begin.
//
//   noGenerators   the first steps, as three short numbered lines, of which
//                  the first is the button that does it, a way into the sample songs for anyone who would rather take
//                  one apart than start from nothing, and the website's
//                  Quick Start for the longer walk through. Over those, the
//                  other way a song begins: from a UST and its backing
//   noClips        Song mode with generators but nothing placed: one faint
//                  line saying how a pattern gets onto the playlist, since
//                  Song mode plays nothing until one does
//
// Quiet on purpose: dim text, no box, one button that stands out. It is in
// the way of nothing, takes no clicks but the buttons', and goes as soon as
// what it describes has happened.
class PlaylistEmptyHint : public juce::Component
{
public:
    enum class State { hidden, noGenerators, noClips };

    // Step 1: the same menu as the playlist's add button, off this one.
    std::function<void (juce::Rectangle<int>)> onAddGenerator;

    // The buttons: the host shows the sample song menu off the first (screen
    // area), and opens the website's Quick Start for the second.
    std::function<void (juce::Rectangle<int>)> onShowSampleSongs;
    std::function<void()> onOpenGuide;

    // The way to begin that is not an instrument: a UST and its backing.
    std::function<void()> onOpenUst;

    PlaylistEmptyHint()
    {
        setInterceptsMouseClicks (false, true);
        for (auto* button : getButtons())
            addChildComponent (*button);

        addButton.setColour (juce::TextButton::buttonColourId, palette::accent());
        addButton.setColour (juce::TextButton::textColourOffId, palette::onAccent());
        addButton.onClick = [this]
        {
            if (onAddGenerator)
                onAddGenerator (addButton.getScreenBounds());
        };
        ustButton.onClick = [this]
        {
            if (onOpenUst)
                onOpenUst();
        };
        sampleButton.onClick = [this]
        {
            if (onShowSampleSongs)
                onShowSampleSongs (sampleButton.getScreenBounds());
        };
        guideButton.onClick = [this]
        {
            if (onOpenGuide)
                onOpenGuide();
        };
    }

    void setState (State newState)
    {
        if (state == newState)
            return;

        state = newState;
        setVisible (state != State::hidden);

        for (auto* button : getButtons())
            button->setVisible (state == State::noGenerators);

        resized();
        repaint();
    }

    State getState() const  { return state; }

    void paint (juce::Graphics& g) override
    {
        if (state == State::noClips)
        {
            g.setColour (juce::Colour (hintColour));
            g.setFont (uiFont (fonts::normal));
            g.drawFittedText (isTouchUi ? TRANS ("Drag along a Generator's row to place its Pattern on the Playlist")
                                        : TRANS ("Drag along a Generator's row to place its Pattern on the Playlist (Paint, B)"),
                              getLocalBounds().reduced (16, 6).withHeight (lineHeight * 2),
                              juce::Justification::centredTop, 2);
            return;
        }

        if (state != State::noGenerators)
            return;

        auto area = blockArea();

        if (hasRoomForTitle())
        {
            g.setColour (juce::Colour (titleColour));
            g.setFont (uiFont (fonts::title, juce::Font::bold));
            g.drawText (TRANS ("Start a song"), area.removeFromTop (titleHeight), juce::Justification::centred);
            area.removeFromTop (titleGap);
        }

        if (! hasRoomForSteps())
            return;

        const auto font = uiFont (fonts::normal);
        const auto steps = getSteps();
        auto block = stepsColumn (area);

        // The first one's words are on its button.
        for (int i = 0; i <= (int) steps.size(); ++i)
        {
            auto row = block.removeFromTop (i == 0 ? addHeight : lineHeight);
            const auto badge = row.removeFromLeft (badgeSize).withSizeKeepingCentre (badgeSize, badgeSize).toFloat();
            row.removeFromLeft (badgeGap);

            g.setColour (palette::accent().withAlpha (0.85f));
            g.fillEllipse (badge);
            g.setColour (palette::onAccent());
            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (juce::String (i + 1), badge, juce::Justification::centred);

            if (i > 0)
            {
                g.setColour (juce::Colour (hintColour));
                g.setFont (font);
                g.drawFittedText (steps[(size_t) i - 1], row, juce::Justification::centredLeft, 1, 0.8f);
            }

            block.removeFromTop (i == 0 ? rowGap : stepGap);
        }
    }

    void resized() override
    {
        auto area = blockArea();

        if (hasRoomForTitle())
            area.removeFromTop (titleHeight + titleGap);

        const auto steps = stepsColumn (area);
        const auto addRow = area.removeFromTop (addHeight);
        area.removeFromTop (rowGap);

        if (hasRoomForSteps())
        {
            addButton.setBounds (addRow.withLeft (steps.getX() + badgeSize + badgeGap).withWidth (addWidth()));
            area.removeFromTop (linesHeight);
        }
        else
        {
            addButton.setBounds (addRow.withSizeKeepingCentre (addWidth(), addHeight));
        }

        ustButton.setBounds (area.removeFromTop (buttonHeight).withSizeKeepingCentre (widthOf (ustButton), buttonHeight));
        area.removeFromTop (rowGap);
        layOutPair (area, sampleButton, guideButton);
    }

private:
    static constexpr juce::uint32 titleColour = 0xffd0d0d6;
    static constexpr juce::uint32 hintColour = 0xff9a9aa4;
    static constexpr int lineHeight = forTouch (22, 28);
    static constexpr int titleHeight = forTouch (24, 32);
    static constexpr int titleGap = 6;
    static constexpr int stepGap = 2;
    static constexpr int badgeSize = forTouch (18, 22);
    static constexpr int badgeGap = 10;
    static constexpr int buttonGap = 10;
    static constexpr int buttonHeight = forTouch (26, touchTarget::button);
    static constexpr int rowGap = 8;
    static constexpr int addHeight = forTouch (32, touchTarget::button);
    static constexpr int linesHeight = 2 * (lineHeight + stepGap) + 12;   // steps 2 and 3

    std::array<juce::TextButton*, 4> getButtons()  { return { &addButton, &ustButton, &sampleButton, &guideButton }; }

    static int widthOf (juce::TextButton& b)  { return juce::jmax (140, b.getBestWidthForHeight (buttonHeight) + 24); }

    int addWidth()  { return addButton.getBestWidthForHeight (addHeight) + 24; }

    // The steps as one block, centred as a whole and left-aligned inside it,
    // so the numbers line up down its left edge: centred line by line, three
    // lines of different lengths read as a ragged shape.
    juce::Rectangle<int> stepsColumn (juce::Rectangle<int> area)
    {
        const auto font = uiFont (fonts::normal);
        auto widest = (float) addWidth();

        for (const auto& step : getSteps())
            widest = juce::jmax (widest, juce::GlyphArrangement::getStringWidth (font, step));

        return area.withSizeKeepingCentre (juce::jmin (area.getWidth(), badgeSize + badgeGap + (int) std::ceil (widest) + 2), area.getHeight());
    }

    bool isStacked (juce::TextButton& a, juce::TextButton& b) const
    {
        return widthOf (a) + buttonGap + widthOf (b) > getWidth() - 32;
    }

    // Side by side, or the second under the first where that is too wide.
    void layOutPair (juce::Rectangle<int>& area, juce::TextButton& a, juce::TextButton& b) const
    {
        auto row = area.removeFromTop (buttonHeight);
        const auto widthA = widthOf (a), widthB = widthOf (b);

        if (isStacked (a, b))
        {
            a.setBounds (row.withSizeKeepingCentre (widthA, buttonHeight));
            area.removeFromTop (6);
            b.setBounds (area.removeFromTop (buttonHeight).withSizeKeepingCentre (widthB, buttonHeight));
        }
        else
        {
            row = row.withSizeKeepingCentre (widthA + buttonGap + widthB, buttonHeight);
            a.setBounds (row.removeFromLeft (widthA));
            row.removeFromLeft (buttonGap);
            b.setBounds (row);
        }

        area.removeFromTop (rowGap);
    }

    int heightOfButtons()
    {
        return addHeight + rowGap + buttonHeight + rowGap + (isStacked (sampleButton, guideButton) ? 2 * buttonHeight + 6 : buttonHeight);
    }

    // The buttons are what can be acted on here: in a low window it is the
    // lines that give way, and then the title.
    bool hasRoomForTitle()  { return titleHeight + titleGap + heightOfButtons() <= getHeight() - 16; }
    bool hasRoomForSteps()  { return titleHeight + titleGap + linesHeight + heightOfButtons() <= getHeight() - 16; }

    // What follows the button. Its pattern is at bar 1 in Song mode and by
    // itself in the row in Pattern mode: placed, in either.
    static std::vector<juce::String> getSteps()
    {
        return {
            isTouchUi ? TRANS ("Double tap the pattern it places, and draw notes")
                      : TRANS ("Double-click the pattern it places, and draw notes in the Piano Roll"),
            isTouchUi ? TRANS ("Play to hear it") : TRANS ("Space to play")
        };
    }

    // All of it, centred in what there is, or at the top when that is too
    // short for it.
    juce::Rectangle<int> blockArea()
    {
        const auto blockHeight = (hasRoomForTitle() ? titleHeight + titleGap : 0) + (hasRoomForSteps() ? linesHeight : 0) + heightOfButtons();
        const auto bounds = getLocalBounds().reduced (16, 8);
        const auto top = bounds.getY() + juce::jmax (0, (bounds.getHeight() - blockHeight) / 2);
        return { bounds.getX(), top, bounds.getWidth(), blockHeight };
    }

    State state = State::hidden;
    juce::TextButton addButton { TRANS ("+ Add an Instrument or a Singer") };
    juce::TextButton ustButton { TRANS ("Start from a UST and a Backing...") };
    juce::TextButton sampleButton { TRANS ("Open a Sample Song...") };
    juce::TextButton guideButton { TRANS ("Quick Start Guide") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlaylistEmptyHint)
};

} // namespace carve::app
