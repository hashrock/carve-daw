#pragma once

#include <algorithm>
#include <functional>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Fonts.h"
#include "Localisation.h"
#include "visual/SongOverlays.h"
#include "visual/TextFonts.h"

namespace carve::app
{

// The device's fonts, shown in a call-out by the button that opens it: each
// with the clip's own words drawn as the video draws them, as a name says
// little of a font, and nothing of whether it has Japanese. It stays open as
// they are tried, reporting every pick; the owner makes the whole of it one
// undo step.
class FontList final : public juce::Component,
                       private juce::ListBoxModel
{
public:
    // `currentFont` is empty for the usual one. The words are shown in the
    // clip's weight, or the nearest each font has.
    FontList (const juce::String& currentFont, const juce::String& text, int clipWeight = model::VisualLook::defaultWeight)
        : current (currentFont), weight (clipWeight)
    {
        // Whatever was installed since the last time.
        visual::refreshTextFonts();

        for (const auto& line : juce::StringArray::fromLines (text))
            if (sample.isEmpty())
                sample = line.trim().substring (0, 24);

        if (sample.isEmpty())
            sample = juce::String::fromUTF8 ("Carve あア亜");

        filter.setTextToShowWhenEmpty (TRANS ("Filter fonts"), juce::Colour (0xff6e6e78));
        filter.setTitle (TRANS ("Filter fonts"));
        filter.setFont (uiFont (fonts::normal));
        filter.onTextChange = [this] { showMatching(); };
        addAndMakeVisible (filter);

        list.setModel (this);
        list.setTitle (TRANS ("Font"));
        list.setRowHeight (48);
        list.setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff1c1c20));
        addAndMakeVisible (list);

        // A phone on its side has little height to give.
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        setSize (260, display != nullptr ? juce::jlimit (180, 420, display->userArea.getHeight() - 80) : 420);
        showMatching();
    }

    ~FontList() override  { list.setModel (nullptr); }

    // The font's name, empty for the usual one.
    std::function<void (const juce::String&)> onPick;

    void resized() override
    {
        auto area = getLocalBounds();
        filter.setBounds (area.removeFromTop (forTouch (26, 36)));
        area.removeFromTop (6);
        list.setBounds (area);
    }

private:
    void showMatching()
    {
        // The rows change under the selection, which picks nothing.
        const juce::ScopedValueSetter<bool> guard (isShowing, true);
        const auto wanted = filter.getText().trim();
        shown.clear();

        if (wanted.isEmpty())
            shown.add ({});

        for (const auto& name : visual::getTextFonts())
            if (name.containsIgnoreCase (wanted))
                shown.add (name);

        list.deselectAllRows();
        list.updateContent();

        if (const auto row = shown.indexOf (current); row >= 0)
            list.selectRow (row);

        list.repaint();
    }

    int getNumRows() override  { return shown.size(); }

    juce::String getNameForRow (int row) override
    {
        return ! juce::isPositiveAndBelow (row, shown.size()) ? juce::String() : shown[row].isEmpty() ? TRANS ("Default") : shown[row];
    }

    void selectedRowsChanged (int row) override
    {
        if (isShowing || ! juce::isPositiveAndBelow (row, shown.size()) || shown[row] == current)
            return;

        current = shown[row];

        if (onPick)
            onPick (current);
    }

    void paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, shown.size()))
            return;

        if (selected)
            g.fillAll (juce::Colour (0xff3d5a80));
        else if (row % 2 == 1)
            g.fillAll (juce::Colour (0xff202024));

        auto area = juce::Rectangle<int> (width, height).reduced (8, 3);
        g.setColour (juce::Colour (selected ? 0xffe8eef6 : 0xff9a9aa4));
        g.setFont (uiFont (fonts::small));
        g.drawText (getNameForRow (row), area.removeFromTop (16), juce::Justification::centredLeft, true);

        const auto words = visual::overlay::pathForWords (sample, shown[row], weight);
        const auto bounds = words->getBounds();

        if (bounds.isEmpty())
            return;

        const auto place = area.toFloat();
        const auto scale = juce::jmin (20.0f / visual::overlay::wordHeight, place.getWidth() / bounds.getWidth(), place.getHeight() / bounds.getHeight());
        g.setColour (juce::Colours::white);
        g.fillPath (*words, juce::AffineTransform::translation (-bounds.getX(), -bounds.getCentreY()).scaled (scale).translated (place.getX(), place.getCentreY()));
    }

    juce::String current, sample;
    int weight;
    juce::StringArray shown;   // the usual one is empty
    bool isShowing = false;
    juce::TextEditor filter;
    juce::ListBox list;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FontList)
};

} // namespace carve::app
