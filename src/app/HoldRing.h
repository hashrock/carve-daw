#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "AccentColour.h"

namespace carve::app
{

// A ring round the finger that closes as a hold goes on, so a press says it
// is about to become something else before it does. Drawn over everything in
// the window and deaf to the mouse.
class HoldRing
{
public:
    static constexpr int holdMs = 500;

    // The ring stays hidden for the first part of the hold, so a tap -- far
    // the commoner thing -- never flashes it.
    static constexpr int delayMs = 150;

    void update (juce::Component* target, juce::Point<float> position, int heldMs)
    {
        auto* top = target != nullptr ? target->getTopLevelComponent() : nullptr;

        if (top == nullptr || heldMs < delayMs)
            return;

        if (ring == nullptr)
        {
            ring = std::make_unique<Ring>();
            top->addAndMakeVisible (*ring);
        }

        ring->setCentrePosition (top->getLocalPoint (target, position.toInt()));
        ring->toFront (false);
        ring->progress = (float) (heldMs - delayMs) / (float) (holdMs - delayMs);
        ring->repaint();
    }

    void hide()  { ring.reset(); }

private:
    struct Ring : juce::Component
    {
        Ring()
        {
            setInterceptsMouseClicks (false, false);
            setSize (diameter, diameter);
        }

        void paint (juce::Graphics& g) override
        {
            const auto area = getLocalBounds().toFloat().reduced (3.0f);
            const auto centre = area.getCentre();
            const auto radius = area.getWidth() * 0.5f;

            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.drawEllipse (area, 5.0f);

            juce::Path arc;
            arc.addCentredArc (centre.x, centre.y, radius, radius, 0.0f,
                               0.0f, juce::MathConstants<float>::twoPi * progress, true);
            g.setColour (palette::accent());
            g.strokePath (arc, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        static constexpr int diameter = 72;
        float progress = 0.0f;
    };

    std::unique_ptr<Ring> ring;
};

} // namespace carve::app
