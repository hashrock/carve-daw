#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "Knobs.h"

namespace carve::app
{

// A titled box of knobs made as the program runs, in as many lines as its
// width takes: an SFZ instrument's own controls, which are as many as its
// author gave it, under names of any length. Scrolls when it is given less
// height than they need. (A panel known beforehand is a KnobSection's, or a
// layout table's: LayoutPage.h.)
class KnobFlow : public juce::Component
{
public:
    explicit KnobFlow (const juce::String& boxTitle) : title (boxTitle)
    {
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);
    }

    // Replaces them all, each a name and what it edits.
    void setKnobs (const std::vector<std::pair<juce::String, std::shared_ptr<KnobParameter>>>& entries)
    {
        knobs.clear();
        for (const auto& [name, parameter] : entries)
        {
            knobs.push_back (std::make_unique<NormalisedKnob> (parameter, name, KnobSize::medium));
            content.addAndMakeVisible (*knobs.back());
        }
        resized();
        repaint();
    }

    bool isEmpty() const  { return knobs.empty(); }

    void refresh()
    {
        for (auto& knob : knobs)
            knob->refresh();
    }

    int getHeightFor (int width) const
    {
        return headerHeight + layOut (width - padding * 2, false) + padding * 2;
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (juce::Colour (0xff2a2a31));
        g.fillRoundedRectangle (getLocalBounds().toFloat(), 3.0f);
        g.setColour (juce::Colour (0xffe0a24f));
        g.setFont (uiFont (fonts::row, juce::Font::bold));
        g.drawText (title, getLocalBounds().removeFromTop (headerHeight).reduced (padding + 2, 0), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (padding);
        area.removeFromTop (headerHeight - padding);
        viewport.setBounds (area);

        // The bar takes its width only when it shows.
        auto width = area.getWidth();
        if (layOut (width, false) > area.getHeight())
            width -= viewport.getScrollBarThickness();
        content.setSize (width, layOut (width, true));
    }

private:
    // The height the knobs take at this width; places them there too when
    // asked.
    int layOut (int width, bool place) const
    {
        // Every cell as wide as the widest, so the lines stand in columns.
        int cell = 1, line = 0;
        for (const auto& knob : knobs)
        {
            cell = juce::jmax (cell, knob->getPreferredWidth() + 4);
            line = juce::jmax (line, knob->getPreferredHeight());
        }

        const auto columns = juce::jmax (1, width / cell);
        for (int i = 0; place && i < (int) knobs.size(); ++i)
            knobs[(size_t) i]->setBounds (i % columns * cell, i / columns * (line + lineGap), cell, line);

        const auto lines = ((int) knobs.size() + columns - 1) / columns;
        return juce::jmax (0, lines * (line + lineGap) - lineGap);
    }

    static constexpr int headerHeight = 26, padding = 6, lineGap = 6;

    juce::String title;
    juce::Component content;
    juce::Viewport viewport;
    std::vector<std::unique_ptr<NormalisedKnob>> knobs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KnobFlow)
};

} // namespace carve::app
