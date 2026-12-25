#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"
#include "Fonts.h"
#include "TouchUi.h"
#include "model/SongModel.h"

namespace carve::app
{

// The song's video turned to `shape`, as one undo step: what every way of
// asking for it does.
inline void chooseVideoShape (model::Song& song, model::Song::VideoShape shape, juce::UndoManager* um)
{
    if (shape == song.getVideoShape())
        return;

    if (um != nullptr)
        um->beginNewTransaction (TRANS ("Video frame"));

    song.setVideoShape (shape, um);
}

// HD / Shorts: which way up the song's video is, always in sight wherever the
// video is seen or its track is. The right-click menu on the picture does the
// same, but nothing on a touch screen says that it is there.
//
// Each half is a button of its own, so VoiceOver reads both and which is on.
class VideoShapeSwitch final : public juce::Component
{
public:
    using Shape = model::Song::VideoShape;

    std::function<void (Shape)> onChoose;

    VideoShapeSwitch()
    {
        landscape.setTooltip (TRANS ("Landscape 16:9 (1280x720)"));
        portrait.setTooltip (TRANS ("Portrait 9:16, short video (720x1280)"));

        for (auto* half : { &landscape, &portrait })
        {
            half->onClick = [this, half] { if (onChoose) onChoose (half->shape); };
            addAndMakeVisible (half);
        }

        setShape (Shape::portrait);
    }

    // The song's, which alone moves the lit half: a press only asks.
    void setShape (Shape shape)
    {
        for (auto* half : { &landscape, &portrait })
            half->setToggleState (half->shape == shape, juce::dontSendNotification);
    }

    static constexpr int preferredHeight = forTouch (26, touchTarget::minimum);
    static constexpr int preferredWidth = forTouch (190, 240);

    void resized() override
    {
        auto area = getLocalBounds();
        landscape.setBounds (area.removeFromLeft (area.getWidth() / 2));
        portrait.setBounds (area);
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff1e1e22));
        g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), corner);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff55555e));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), corner, 1.0f);
    }

private:
    static constexpr float corner = 5.0f;

    // The frame itself, drawn in its proportions, and what it is called.
    struct Half final : juce::Button
    {
        Half (const juce::String& name, const juce::String& proportions, Shape shapeToChoose)
            : juce::Button (name + " " + proportions), shape (shapeToChoose), label (name), ratio (proportions)
        {
            setWantsKeyboardFocus (false);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const bool on = getToggleState();

            if (on || highlighted || down)
            {
                g.setColour (on ? palette::strongAccent() : juce::Colours::white.withAlpha (down ? 0.12f : 0.06f));
                g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), corner);
            }

            const auto ink = on ? palette::onStrongAccent() : juce::Colour (0xffb8b8c0);
            const juce::Font nameFont (uiFont (fonts::small, juce::Font::bold));
            const juce::Font ratioFont (uiFont (fonts::small));
            const auto nameWidth = juce::GlyphArrangement::getStringWidth (nameFont, label);
            const auto ratioWidth = juce::GlyphArrangement::getStringWidth (ratioFont, ratio);

            constexpr float longSide = 15.0f, shortSide = longSide * 9.0f / 16.0f, gap = 5.0f;
            const bool upright = shape == Shape::portrait;
            const auto frameWidth = upright ? shortSide : longSide;

            auto row = getLocalBounds().toFloat().withSizeKeepingCentre (frameWidth + gap + nameWidth + gap + ratioWidth, (float) getHeight());
            const auto frame = row.removeFromLeft (frameWidth).withSizeKeepingCentre (frameWidth, upright ? longSide : shortSide);
            row.removeFromLeft (gap);

            g.setColour (ink);
            g.drawRoundedRectangle (frame, 1.5f, 1.4f);

            // A little over what was measured, so that rounding cuts nothing.
            g.setFont (nameFont);
            g.drawText (label, row.removeFromLeft (nameWidth).expanded (1.0f, 0.0f), juce::Justification::centred, false);
            row.removeFromLeft (gap);
            g.setFont (ratioFont);
            g.setColour (ink.withMultipliedAlpha (0.8f));
            g.drawText (ratio, row.expanded (1.0f, 0.0f), juce::Justification::centred, false);
        }

        const Shape shape;

    private:
        const juce::String label, ratio;
    };

    Half landscape { "HD", "16:9", Shape::landscape };
    Half portrait { "Shorts", "9:16", Shape::portrait };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VideoShapeSwitch)
};

} // namespace carve::app
