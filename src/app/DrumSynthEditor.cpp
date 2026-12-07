#include "DrumSynthEditor.h"

namespace carve::app
{

DrumSynthEditor::DrumSynthEditor (plugins::DrumSynthPlugin& drums)
    : plugin (drums), presetBar (drums)
{
    auto isAlive = [this] { return plugin != nullptr; };
    using S = KnobSize;

    auto knob = [&isAlive] (te::AutomatableParameter::Ptr parameter, const juce::String& name, KnobSize size)
    {
        return std::make_unique<ParameterKnob> (*parameter, name, size, isAlive);
    };

    // Kick: the one drum with a sound of its own to shape, two knobs wide.
    {
        auto& column = addColumn ({ Drum::kick }, 2);
        column.section->addKnob (knob (drums.kickLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.kickTune, "Tune", S::medium));
        column.section->addKnob (knob (drums.kickDecay, "Decay", S::medium));
        column.section->newRow();
        column.section->addKnob (knob (drums.kickSweep, "Sweep", S::small));
        column.section->addKnob (knob (drums.kickDrive, "Drive", S::small));
        column.section->addKnob (knob (drums.kickClick, "Click", S::small));
    }
    {
        auto& column = addColumn ({ Drum::rim }, 1);
        column.section->addKnob (knob (drums.rimLevel, "Level", S::large));
    }
    {
        auto& column = addColumn ({ Drum::snare }, 1);
        column.section->addKnob (knob (drums.snareLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.snareSnappy, "Snappy", S::small));
        column.section->newRow();
        column.section->addKnob (knob (drums.snareDecay, "Decay", S::small));
    }
    {
        auto& column = addColumn ({ Drum::clap }, 1);
        column.section->addKnob (knob (drums.clapLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.clapDecay, "Decay", S::medium));
    }
    {
        auto& column = addColumn ({ Drum::closedHat }, 1);
        column.section->addKnob (knob (drums.closedHatLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.closedHatDecay, "Decay", S::medium));
    }
    {
        auto& column = addColumn ({ Drum::openHat }, 1);
        column.section->addKnob (knob (drums.openHatLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.openHatDecay, "Decay", S::medium));
    }
    {
        auto& column = addColumn ({ Drum::lowTom, Drum::midTom, Drum::highTom }, 2);
        column.section->addKnob (knob (drums.tomLevel, "Level", S::large));
        column.section->newRow();
        column.section->addKnob (knob (drums.tomDecay, "Decay", S::medium));
    }
    {
        auto& column = addColumn ({ Drum::cowbell }, 1);
        column.section->addKnob (knob (drums.cowbellLevel, "Level", S::large));
    }

    addAndMakeVisible (presetBar);

    int width = margin * 2 - columnGap;
    int columnHeight = 0;

    for (auto& column : columns)
    {
        width += getColumnWidth (*column) + columnGap;
        columnHeight = juce::jmax (columnHeight, padHeight + column->section->getPreferredHeight());
    }

    setSize (width, PresetBar::height + margin * 2 + columnHeight);

    for (auto& column : columns)
        for (auto& pad : column->pads)
            pad->resetActivity (drums.getActivity (pad->getDrum()).hits);

    startTimerHz (refreshHz);
}

void DrumSynthEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));

    g.setColour (juce::Colour (0xff2a2a31));

    for (auto& column : columns)
        g.fillRoundedRectangle (column->bounds.toFloat(), 3.0f);
}

void DrumSynthEditor::resized()
{
    auto area = getLocalBounds();
    presetBar.setBounds (area.removeFromTop (PresetBar::height));
    area.reduce (margin, margin);

    for (auto& column : columns)
    {
        column->bounds = area.removeFromLeft (getColumnWidth (*column));
        area.removeFromLeft (columnGap);

        auto inner = column->bounds;
        auto padRow = inner.removeFromTop (padHeight).reduced (4, 4);
        const int padWidth = padRow.getWidth() / (int) column->pads.size();

        for (auto& pad : column->pads)
            pad->setBounds (padRow.removeFromLeft (padWidth).reduced (1, 0));

        column->section->setBounds (inner.withHeight (column->section->getPreferredHeight()));
    }
}

DrumSynthEditor::Pad::Pad (Drum drumToPlay, const juce::String& drumName, int midiNote)
    : juce::Button (drumName), drum (drumToPlay), name (drumName),
      note (juce::MidiMessage::getMidiNoteName (midiNote, true, true, 3))
{
    setTooltip (TRANS ("MIDI note <n>").replace ("<n>", juce::String (midiNote)));
    setWantsKeyboardFocus (false);
}

void DrumSynthEditor::Pad::showActivity (const plugins::DrumSynthPlugin::DrumActivity& activity, double nowMs)
{
    if (activity.hits != seenHits)
    {
        seenHits = activity.hits;
        lastHitMs = nowMs;
    }

    const bool flashing = lastHitMs > 0.0 && nowMs - lastHitMs < minimumFlashSeconds * 1000.0;
    setLit (flashing || activity.sounding);
}

void DrumSynthEditor::Pad::resetActivity (std::uint32_t hits)
{
    seenHits = hits;
    lastHitMs = 0.0;
    setLit (false);
}

void DrumSynthEditor::Pad::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    auto area = getLocalBounds().toFloat();
    const bool bright = down || lit;
    g.setColour (bright ? juce::Colour (0xffe0a24f)
                        : highlighted ? juce::Colour (0xff4a4a54) : juce::Colour (0xff3a3a42));
    g.fillRoundedRectangle (area, 4.0f);

    const auto textColour = bright ? juce::Colour (0xff232327) : juce::Colour (0xffe8e8ec);
    auto bounds = getLocalBounds();
    g.setColour (textColour);
    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText (name, bounds.removeFromTop (bounds.getHeight() / 2 + 2), juce::Justification::centredBottom);
    g.setColour (textColour.withAlpha (0.7f));
    g.setFont (uiFont (fonts::small));
    g.drawText (note, bounds, juce::Justification::centredTop);
}

void DrumSynthEditor::Pad::setLit (bool shouldBeLit)
{
    if (lit == shouldBeLit)
        return;

    lit = shouldBeLit;
    repaint();
}

int DrumSynthEditor::getColumnWidth (const Column& column)
{
    return column.units * unitWidth + (column.units - 1) * columnGap;
}

DrumSynthEditor::Column& DrumSynthEditor::addColumn (std::initializer_list<Drum> drums, int units)
{
    auto column = std::make_unique<Column>();
    column->units = units;

    // Short names on the pads -- "Low Tom" does not fit a pad -- with the
    // note under each, so the pads double as the key map for drawing a
    // pattern.
    static const char* padNames[] { "Kick", "Rim", "Snare", "Clap", "CH", "OH",
                                    "LT", "MT", "HT", "Bell" };

    for (auto drum : drums)
    {
        const int note = plugins::DrumSynthPlugin::getNoteForDrum (drum);

        auto pad = std::make_unique<Pad> (drum, padNames[(int) drum], note);
        pad->onClick = [this, note]
        {
            if (onPreviewNote)
                onPreviewNote (note, previewVelocity);
        };
        addAndMakeVisible (*pad);
        column->pads.push_back (std::move (pad));
    }

    // The pad is the column's title, and the column box is painted here,
    // around pad and knobs together.
    column->section = std::make_unique<KnobSection> (juce::String());
    column->section->setCentred (true);
    column->section->setDrawsBackground (false);
    addAndMakeVisible (*column->section);

    columns.push_back (std::move (column));
    return *columns.back();
}

void DrumSynthEditor::timerCallback()
{
    if (plugin == nullptr)
    {
        // EditSync deleted the plugin under us; the window is about to be
        // closed, so stop touching anything until it is.
        setEnabled (false);
        stopTimer();
        return;
    }

    for (auto& column : columns)
        column->section->refresh();

    if (auto* drums = dynamic_cast<plugins::DrumSynthPlugin*> (plugin.get()))
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();

        for (auto& column : columns)
            for (auto& pad : column->pads)
                pad->showActivity (drums->getActivity (pad->getDrum()), now);
    }
}

} // namespace carve::app
