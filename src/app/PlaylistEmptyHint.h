#pragma once

#include <functional>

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
//   noGenerators   the first steps, as three short lines, and a way into
//                  the sample songs for anyone who would rather take one
//                  apart than start from nothing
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

    // The button: the host shows the sample song menu off it (screen area).
    std::function<void (juce::Rectangle<int>)> onShowSampleSongs;

    PlaylistEmptyHint()
    {
        setInterceptsMouseClicks (false, true);
        addChildComponent (sampleButton);
        sampleButton.onClick = [this]
        {
            if (onShowSampleSongs)
                onShowSampleSongs (sampleButton.getScreenBounds());
        };
    }

    void setState (State newState)
    {
        if (state == newState)
            return;

        state = newState;
        setVisible (state != State::hidden);
        sampleButton.setVisible (state == State::noGenerators);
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
        g.drawText (TRANS ("Start a song"), area.removeFromTop (lineHeight + 6), juce::Justification::centred);
        area.removeFromTop (4);

        const juce::String steps[] = {
            TRANS ("1. + Generator: add an instrument"),
            isTouchUi ? TRANS ("2. Double tap its pattern, then tap or drag to draw notes in the Piano Roll")
                      : TRANS ("2. Double-click its pattern, then click or drag to draw notes in the Piano Roll"),
            isTouchUi ? TRANS ("3. Play to hear it") : TRANS ("3. Space to play")
        };

        g.setFont (uiFont (fonts::normal));
        g.setColour (juce::Colour (hintColour));

        for (const auto& step : steps)
            g.drawFittedText (step, area.removeFromTop (lineHeight), juce::Justification::centred, 1);
    }

    void resized() override
    {
        auto area = stepsArea();
        area.removeFromTop (lineHeight + 6 + 4 + 3 * lineHeight + 12);
        const auto width = juce::jmax (180, sampleButton.getBestWidthForHeight (buttonHeight) + 24);
        sampleButton.setBounds (area.removeFromTop (buttonHeight).withSizeKeepingCentre (width, buttonHeight));
    }

private:
    static constexpr juce::uint32 titleColour = 0xffb8b8c0;
    static constexpr juce::uint32 hintColour = 0xff8a8a94;
    static constexpr int lineHeight = forTouch (22, 28);
    static constexpr int buttonHeight = forTouch (26, touchTarget::button);
    static constexpr int blockHeight = lineHeight + 6 + 4 + 3 * lineHeight + 12 + buttonHeight;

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

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlaylistEmptyHint)
};

} // namespace carve::app
