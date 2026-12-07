#pragma once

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
//   noGenerators   the first steps, as three short numbered lines, a way
//                  into the sample songs for anyone who would rather take
//                  one apart than start from nothing, and the website's
//                  Quick Start for the longer walk through
//   noClips        Song mode with generators but nothing placed: one faint
//                  line saying how a pattern gets onto the playlist, since
//                  Song mode plays nothing until one does
//
// Quiet on purpose: dim text, no box, the button an ordinary one. It is in
// the way of nothing, takes no clicks but the button's, and goes as soon as
// what it describes has happened.
class PlaylistEmptyHint : public juce::Component
{
public:
    enum class State { hidden, noGenerators, noClips };

    // The buttons: the host shows the sample song menu off the first (screen
    // area), and opens the website's Quick Start for the second.
    std::function<void (juce::Rectangle<int>)> onShowSampleSongs;
    std::function<void()> onOpenGuide;

    PlaylistEmptyHint()
    {
        setInterceptsMouseClicks (false, true);
        addChildComponent (sampleButton);
        addChildComponent (guideButton);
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
        sampleButton.setVisible (state == State::noGenerators);
        guideButton.setVisible (state == State::noGenerators);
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

        auto area = stepsArea();

        g.setColour (juce::Colour (titleColour));
        g.setFont (uiFont (fonts::title, juce::Font::bold));
        g.drawText (TRANS ("Start a song"), area.removeFromTop (titleHeight), juce::Justification::centred);
        area.removeFromTop (titleGap);

        // The steps as one block, centred as a whole and left-aligned inside
        // it, so the numbers line up down its left edge: centred line by
        // line, three lines of different lengths read as a ragged shape.
        const auto font = uiFont (fonts::normal);
        const auto steps = getSteps();
        float widest = 0.0f;

        for (const auto& step : steps)
            widest = juce::jmax (widest, juce::GlyphArrangement::getStringWidth (font, step));

        const auto blockWidth = juce::jmin (area.getWidth(), badgeSize + badgeGap + (int) std::ceil (widest) + 2);
        auto block = area.withSizeKeepingCentre (blockWidth, area.getHeight());

        for (int i = 0; i < (int) steps.size(); ++i)
        {
            auto row = block.removeFromTop (lineHeight);
            const auto badge = row.removeFromLeft (badgeSize).withSizeKeepingCentre (badgeSize, badgeSize).toFloat();
            row.removeFromLeft (badgeGap);

            g.setColour (juce::Colour (palette::accent).withAlpha (0.85f));
            g.fillEllipse (badge);
            g.setColour (juce::Colour (palette::onAccent));
            g.setFont (uiFont (fonts::small, juce::Font::bold));
            g.drawText (juce::String (i + 1), badge, juce::Justification::centred);

            g.setColour (juce::Colour (hintColour));
            g.setFont (font);
            g.drawFittedText (steps[(size_t) i], row, juce::Justification::centredLeft, 1, 0.8f);
            block.removeFromTop (stepGap);
        }
    }

    void resized() override
    {
        auto area = stepsArea();
        area.removeFromTop (blockHeight - buttonHeight);
        auto row = area.removeFromTop (buttonHeight);

        const auto widthOf = [] (juce::TextButton& b) { return juce::jmax (140, b.getBestWidthForHeight (buttonHeight) + 24); };
        const auto sampleWidth = widthOf (sampleButton), guideWidth = widthOf (guideButton);
        const auto total = sampleWidth + buttonGap + guideWidth;

        // Side by side, or the guide under the samples where that is too wide.
        if (total <= row.getWidth())
        {
            row = row.withSizeKeepingCentre (total, buttonHeight);
            sampleButton.setBounds (row.removeFromLeft (sampleWidth));
            row.removeFromLeft (buttonGap);
            guideButton.setBounds (row);
        }
        else
        {
            sampleButton.setBounds (row.withSizeKeepingCentre (sampleWidth, buttonHeight));
            guideButton.setBounds (row.translated (0, buttonHeight + 6).withSizeKeepingCentre (guideWidth, buttonHeight));
        }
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
    static constexpr int blockHeight = titleHeight + titleGap + 3 * (lineHeight + stepGap) + 12 + buttonHeight;

    static std::vector<juce::String> getSteps()
    {
        return {
            TRANS ("+ Generator: add an instrument"),
            isTouchUi ? TRANS ("Double tap its pattern, then tap or drag to draw notes in the Piano Roll")
                      : TRANS ("Double-click its pattern, then click or drag to draw notes in the Piano Roll"),
            isTouchUi ? TRANS ("Play to hear it") : TRANS ("Space to play")
        };
    }

    // The block of steps, centred in what there is, or at the top when that
    // is too short for it.
    juce::Rectangle<int> stepsArea() const
    {
        const auto bounds = getLocalBounds().reduced (16, 8);
        const auto top = bounds.getY() + juce::jmax (0, (bounds.getHeight() - blockHeight) / 2);
        return { bounds.getX(), top, bounds.getWidth(), blockHeight };
    }

    State state = State::hidden;
    juce::TextButton sampleButton { TRANS ("Open a Sample Song...") };
    juce::TextButton guideButton { TRANS ("Quick Start Guide") };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlaylistEmptyHint)
};

} // namespace carve::app
