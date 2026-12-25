#include "WavetableEditor.h"

namespace carve::app
{

WavetableEditor::WavetableEditor (std::unique_ptr<WavetableControls> controlsToUse)
    : controls (std::move (controlsToUse)), presetBar (controls->createPresetBar())
{
    namespace ids = wt::ids;
    using S = KnobSize;
    auto isAlive = [this] { return controls->isAlive(); };
    auto state = controls->getState();
    auto* undo = controls->getUndoManager();

    auto knob = [this] (wt::Param p, const juce::String& name, KnobSize size = KnobSize::small)
    {
        return std::make_unique<NormalisedKnob> (controls->getParameter (p), name, size);
    };

    auto choice = [state, isAlive, undo] (const juce::Identifier& id, const juce::StringArray& names, int defaultValue = 0)
    {
        return std::make_unique<PropertyChoiceBox> (state, id, names, isAlive, defaultValue, undo);
    };

    auto toggle = [state, isAlive, undo] (const juce::Identifier& id, const juce::String& text, bool defaultValue)
    {
        return std::make_unique<PropertyToggleButton> (state, id, text, isAlive, defaultValue, undo);
    };

    //======================================================================
    for (int o = 0; o < 2; ++o)
    {
        auto& panel = *(oscPanels[(size_t) o] = std::make_unique<OscPanel> (*this, o));
        auto p = [o] (wt::Param ofA) { return wt::oscParam (o, ofA); };

        auto& s = panel.section;
        s.addHeaderControl (toggle (ids::oscOn (o), "On", o == 0));
        s.addHeaderControl (choice (ids::oscWarp (o), wt::getWarpNames()));
        s.addKnob (knob (p (wt::aPosition), "Position", S::medium));
        s.addKnob (knob (p (wt::aWarpAmount), "Warp", S::medium));
        s.addKnob (knob (p (wt::aSemitones), "Semi"));
        s.addKnob (knob (p (wt::aCents), "Fine"));
        s.addKnob (knob (p (wt::aLevel), "Level", S::medium));
        s.addKnob (knob (p (wt::aPan), "Pan"));
        s.newRow();
        s.addKnob (std::make_unique<PropertyKnob> (state, ids::oscVoices (o), "Unison", S::small,
                                                   1.0, (double) wt::maxUnison, 1.0, "", isAlive, 1.0, undo));
        s.addKnob (knob (p (wt::aDetune), "Detune"));
        s.addKnob (knob (p (wt::aBlend), "Blend"));
        s.addKnob (knob (p (wt::aWidth), "Width"));
        s.addKnob (knob (p (wt::aPhase), "Phase"));
        s.addKnob (knob (p (wt::aRandomPhase), "Rand"));

        addAndMakeVisible (panel);
    }

    //======================================================================
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Sub"));
        s.addHeaderControl (toggle ("subOn", "On", false));
        s.addHeaderControl (choice ("subShape", { "Sine", "Triangle", "Saw", "Square" }));
        s.addHeaderControl (std::make_unique<PropertyChoiceBox> (state, "subOctave", juce::StringArray { "-2 oct", "-1 oct", "0 oct" },
                                                                 juce::Array<int> { -2, -1, 0 }, isAlive, -1, undo));
        s.addKnob (knob (wt::subLevel, "Level", S::medium));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Noise"));
        s.addHeaderControl (toggle ("noiseOn", "On", false));
        s.addKnob (knob (wt::noiseLevel, "Level", S::medium));
        s.addKnob (knob (wt::noiseColour, "Colour"));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Filter"));
        s.addHeaderControl (choice ("filterType", wt::getFilterTypeNames()));
        s.addKnob (knob (wt::cutoff, "Cutoff", S::large));
        s.addKnob (knob (wt::resonance, "Res", S::medium));
        s.addKnob (knob (wt::drive, "Drive"));
        s.addKnob (knob (wt::keyTrack, "Key"));
        s.addKnob (knob (wt::filterEnv, "Env 2"));
    }
    {
        auto& s = page.add (std::make_unique<KnobSection> ("Voice"));
        s.addHeaderControl (std::make_unique<PropertyChoiceBox> (state, "polyphony",
                                                                 juce::StringArray { "Mono", "2", "4", "6", "8", "12", "16" },
                                                                 juce::Array<int> { 1, 2, 4, 6, 8, 12, 16 }, isAlive, 8, undo));
        s.addHeaderControl (toggle ("legato", "Legato", false));
        s.addKnob (knob (wt::glide, "Glide"));
        s.addKnob (knob (wt::velocity, "Velocity"));
        s.addKnob (knob (wt::volume, "Volume", S::large));
    }

    page.newRow();

    auto envelope = [&] (const juce::String& title, wt::Param attack)
    {
        auto& s = page.add (std::make_unique<KnobSection> (title));
        s.addKnob (knob (attack, "A"));
        s.addKnob (knob ((wt::Param) (attack + 1), "D"));
        s.addKnob (knob ((wt::Param) (attack + 2), "S"));
        s.addKnob (knob ((wt::Param) (attack + 3), "R"));
    };

    envelope ("Amp", wt::ampAttack);
    envelope ("Env 2", wt::env2Attack);
    envelope ("Env 3", wt::env3Attack);

    for (int i = 0; i < 2; ++i)
    {
        auto& s = page.add (std::make_unique<KnobSection> ("LFO " + juce::String (i + 1)));
        s.addHeaderControl (choice (ids::lfoShape (i), wt::getLfoShapeNames()));
        s.addHeaderControl (choice (ids::lfoSync (i), wt::getLfoSyncNames()));
        s.addHeaderControl (toggle (ids::lfoRetrigger (i), "Retrig", true));
        s.addKnob (knob (i == 0 ? wt::lfo1Rate : wt::lfo2Rate, "Rate", S::medium));
    }

    page.newRow();

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        if (i == wt::numModSlots / 2)
            page.newRow();

        auto& s = page.add (std::make_unique<KnobSection> (juce::String (i + 1)));
        s.addHeaderControl (choice (ids::modSource (i), wt::getModSourceNames()));
        s.addHeaderControl (choice (ids::modDest (i), wt::getModDestNames()));
        s.addKnob (knob ((wt::Param) (wt::mod1Amount + i), "Amount"));
    }

    if (presetBar != nullptr)
        addAndMakeVisible (*presetBar);

    addAndMakeVisible (page);

    const int oscWidth = juce::jmax (oscPanels[0]->getPreferredWidth(), oscPanels[1]->getPreferredWidth());
    const int width = juce::jmax (minWidth, page.getPreferredWidth(), 2 * oscWidth + 3 * margin);
    setNaturalSize (width, getPresetBarHeight() + oscPanels[0]->getPreferredHeight() + margin + page.getPreferredHeight());

    startTimerHz (30);
}

void WavetableEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff232327));
}

int WavetableEditor::getFoldedHeight (int width) const
{
    int height = getPresetBarHeight() + page.getHeightFor (width);

    for (auto& panel : oscPanels)
        height += panel->getHeightFor (width - margin * 2) + margin;

    return height;
}

void WavetableEditor::resized()
{
    auto area = getLocalBounds();
    if (presetBar != nullptr)
        presetBar->setBounds (area.removeFromTop (getPresetBarHeight()));

    // One oscillator under the other where there is no room beside.
    if (isFolded())
    {
        for (auto& panel : oscPanels)
        {
            area.removeFromTop (margin);
            const int width = area.getWidth() - margin * 2;
            panel->setBounds (area.removeFromTop (panel->getHeightFor (width)).reduced (margin, 0));
        }

        page.setBounds (area);
        return;
    }

    auto top = area.removeFromTop (oscPanels[0]->getPreferredHeight() + margin).reduced (margin, 0).withTrimmedTop (margin);
    const int half = (top.getWidth() - margin) / 2;
    oscPanels[0]->setBounds (top.removeFromLeft (half));
    top.removeFromLeft (margin);
    oscPanels[1]->setBounds (top);

    page.setBounds (area);
}

WavetableEditor::WaveView::WaveView (WavetableEditor& e, int oscIndex) : editor (e), osc (oscIndex)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void WavetableEditor::WaveView::update (std::shared_ptr<const wt::Table> newTable, float knobPosition, float livePosition, bool enabled)
{
    const bool changed = newTable != table;

    if (! changed && std::abs (knobPosition - position) < 1.0e-4f && std::abs (livePosition - live) < 1.0e-4f && enabled == on)
        return;

    table = std::move (newTable);
    position = knobPosition;
    live = livePosition;
    on = enabled;

    if (changed)
        rebuildFrames();

    repaint();
}

void WavetableEditor::WaveView::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff1b1b20));
    g.fillRoundedRectangle (bounds, 3.0f);

    auto label = getLocalBounds().removeFromTop (labelHeight).reduced (6, 0);
    g.setFont (uiFont (fonts::normal, juce::Font::bold));
    g.setColour (palette::accent());
    const juce::String title = osc == 0 ? "OSC A" : "OSC B";
    g.drawText (title, label, juce::Justification::centredLeft);

    const int titleWidth = juce::GlyphArrangement::getStringWidthInt (juce::Font (uiFont (fonts::normal, juce::Font::bold)), title) + 10;
    auto name = label.withTrimmedLeft (titleWidth);
    g.setFont (uiFont (fonts::normal));
    g.setColour (juce::Colour (0xffd8d8e0));
    nameArea = name.withWidth (juce::jmin (name.getWidth(), 260));
    g.drawText ((table != nullptr ? table->name : juce::String ("-")) + juce::String::fromUTF8 (" \xe2\x96\xbe"),
                nameArea, juce::Justification::centredLeft);

    if (table != nullptr)
    {
        g.setFont (uiFont (fonts::small));
        g.setColour (juce::Colour (0xff8a8a94));
        g.drawText (juce::String (table->numFrames) + (table->numFrames == 1 ? " frame" : " frames"),
                    label, juce::Justification::centredRight);
    }

    if (message.isNotEmpty())
    {
        g.setColour (juce::Colour (0xffe06a5a));
        g.setFont (uiFont (fonts::small));
        g.drawText (message, getLocalBounds().removeFromBottom (18).reduced (6, 0), juce::Justification::centredLeft);
    }

    if (table == nullptr || framePaths.empty())
        return;

    const float alpha = on ? 1.0f : 0.35f;

    for (size_t i = framePaths.size(); i-- > 0;)
    {
        g.setColour (juce::Colour (0xff6c7a8c).withAlpha (0.35f * alpha));
        g.strokePath (framePaths[i], juce::PathStrokeType (1.0f));
    }

    auto drawAt = [&] (float pos, juce::Colour colour, float thickness)
    {
        const auto path = framePath (pos);
        g.setColour (colour.withMultipliedAlpha (alpha));
        g.strokePath (path, juce::PathStrokeType (thickness, juce::PathStrokeType::curved));
    };

    drawAt (position, juce::Colour (0xff6fc3ef), 2.0f);

    if (live >= 0.0f && std::abs (live - position) > 0.002f)
        drawAt (live, palette::accent(), 1.5f);
}

void WavetableEditor::WaveView::mouseDown (const juce::MouseEvent& e)
{
    if (e.y < labelHeight + 4)
        showTableMenu();
}

juce::Rectangle<float> WavetableEditor::WaveView::plotArea() const
{
    return getLocalBounds().toFloat().withTrimmedTop ((float) labelHeight).reduced (8.0f, 6.0f);
}

juce::Rectangle<float> WavetableEditor::WaveView::frameArea (float depth) const
{
    auto area = plotArea();
    const float shiftX = area.getWidth() * 0.18f, shiftY = area.getHeight() * 0.42f;
    const auto box = area.withWidth (area.getWidth() - shiftX).withHeight (area.getHeight() - shiftY);
    return box.translated (shiftX * depth, shiftY * (1.0f - depth));
}

juce::Path WavetableEditor::WaveView::framePath (float pos) const
{
    juce::Path path;

    if (table == nullptr || table->numFrames == 0)
        return path;

    const float x = pos * (float) (table->numFrames - 1);
    const int f0 = juce::jlimit (0, table->numFrames - 1, (int) x);
    const int f1 = juce::jmin (f0 + 1, table->numFrames - 1);
    const float t = x - (float) f0;
    const auto area = frameArea (pos);
    const float* a = table->raw.data() + (size_t) f0 * wt::frameSize;
    const float* b = table->raw.data() + (size_t) f1 * wt::frameSize;

    for (int i = 0; i <= pointsPerFrame; ++i)
    {
        const int index = juce::jmin (wt::frameSize - 1, i * wt::frameSize / pointsPerFrame);
        const float v = a[index] + (b[index] - a[index]) * t;
        const juce::Point<float> p (area.getX() + area.getWidth() * (float) i / pointsPerFrame,
                                    area.getCentreY() - v * area.getHeight() * 0.45f);

        if (i == 0)
            path.startNewSubPath (p);
        else
            path.lineTo (p);
    }

    return path;
}

void WavetableEditor::WaveView::rebuildFrames()
{
    framePaths.clear();

    if (table == nullptr)
        return;

    const int drawn = juce::jmin (table->numFrames, maxDrawnFrames);

    for (int i = 0; i < drawn; ++i)
        framePaths.push_back (framePath (drawn > 1 ? (float) i / (float) (drawn - 1) : 0.0f));
}

void WavetableEditor::WaveView::showTableMenu()
{
    auto& c = *editor.controls;

    if (! c.isAlive())
        return;

    const int current = c.hasImportedTable (osc) ? -1 : wt::readChoices (c.getState()).table[(size_t) osc];
    juce::PopupMenu menu;
    juce::StringArray categories;

    for (int i = 0; i < wt::getNumFactoryTables(); ++i)
        categories.addIfNotAlreadyThere (wt::getFactoryTableCategory (i));

    for (const auto& category : categories)
    {
        juce::PopupMenu sub;
        bool holdsCurrent = false;

        for (int i = 0; i < wt::getNumFactoryTables(); ++i)
        {
            if (wt::getFactoryTableCategory (i) != category)
                continue;

            sub.addItem (1 + i, wt::getFactoryTableName (i), true, i == current);
            holdsCurrent = holdsCurrent || i == current;
        }

        menu.addSubMenu (category, sub, true, nullptr, holdsCurrent);
    }

    menu.addSeparator();
    menu.addItem (importId, TRANS ("Import from audio file..."));

    showMenuForThisPlatform (menu, juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (nameArea)),
                                          [safe = juce::Component::SafePointer<WaveView> (this)] (int result)
    {
        if (safe == nullptr || result == 0)
            return;

        auto& chosen = *safe->editor.controls;

        if (! chosen.isAlive())
            return;

        if (result == importId)
            safe->chooseFile();
        else
        {
            chosen.selectFactoryTable (safe->osc, result - 1);
            safe->setMessage ({});
        }
    });
}

void WavetableEditor::WaveView::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> (TRANS ("Import a wavetable"),
                                                   juce::File::getSpecialLocation (juce::File::userHomeDirectory),
                                                   "*.wav;*.aif;*.aiff;*.flac");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<WaveView> (this)] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || fc.getResult() == juce::File())
            return;

        if (auto& c = *safe->editor.controls; c.isAlive())
            safe->setMessage (c.importTable (safe->osc, fc.getResult()));
    });
}

WavetableEditor::OscPanel::OscPanel (WavetableEditor& e, int oscIndex) : view (e, oscIndex), section ({})
{
    addAndMakeVisible (view);
    addAndMakeVisible (section);
}

void WavetableEditor::OscPanel::resized()
{
    auto area = getLocalBounds();
    view.setBounds (area.removeFromTop (viewHeight));
    area.removeFromTop (4);
    section.setBounds (area);
}

void WavetableEditor::timerCallback()
{
    if (! controls->isAlive())
    {
        // The sync deleted the plugin under us; the window is about to close.
        setEnabled (false);
        stopTimer();
        return;
    }

    page.refresh();

    for (int o = 0; o < 2; ++o)
    {
        auto& panel = *oscPanels[(size_t) o];
        panel.section.refresh();
        panel.view.update (controls->getTable (o),
                           controls->getParameterValue (wt::oscParam (o, wt::aPosition)),
                           controls->getLivePosition (o),
                           wt::readChoices (controls->getState()).oscOn[(size_t) o]);
    }
}

} // namespace carve::app
