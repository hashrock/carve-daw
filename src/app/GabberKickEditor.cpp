#include "GabberKickEditor.h"
#include "MessageBoxes.h"

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::app
{

GabberKickEditor::GabberKickEditor (plugins::PluginRef ref)
    : InstrumentEditorBase (std::move (ref), Presets::bar)
{
    hit.onClick = [this]
    {
        if (onPreviewNote)
            onPreviewNote (plugins::GabberKickTarget::rootNote, 127);
    };
    hit.setTooltip (TRANS ("Play the kick (MIDI note 36; other notes repitch it)"));
    addAndMakeVisible (hit);

    status.setFont (uiFont (fonts::small));
    status.setJustificationType (juce::Justification::centredRight);
    status.setColour (juce::Label::textColourId, juce::Colour (dimText));
    addAndMakeVisible (status);

    buildSource();
    buildOutput();

    stageTabs = std::make_unique<StageTabs> (*this);
    addAndMakeVisible (*stageTabs);
    stagePanel = std::make_unique<StagePanel> (*this);
    addAndMakeVisible (*stagePanel);
    noStages.setFont (uiFont (fonts::small));
    noStages.setJustificationType (juce::Justification::centred);
    noStages.setColour (juce::Label::textColourId, juce::Colour (dimText));
    noStages.setText (TRANS ("No drive stages: the kick goes straight to the output. + adds one."), juce::dontSendNotification);
    addChildComponent (noStages);

    setSize (defaultWidth, minHeight);
    selectStage (0);
    startPolling (30);
}

void GabberKickEditor::paint (juce::Graphics& g)
{
    InstrumentEditorBase::paint (g);
    g.setColour (juce::Colour (panelColour));

    for (auto area : { sourceArea, outputArea, stageArea })
        g.fillRoundedRectangle (area.toFloat(), 3.0f);

    g.setColour (juce::Colour (dimText));
    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText ("KICK", sourceArea.reduced (8, 3).removeFromTop (titleHeight), juce::Justification::centredLeft);
    g.drawText ("OUTPUT", outputArea.reduced (8, 3).removeFromTop (titleHeight), juce::Justification::centredLeft);
    g.drawText ("DRIVE STAGES", stagesLabelArea.withTrimmedLeft (8), juce::Justification::centredLeft);

    if (! isFoldedAt (getWidth()))
    {
        g.setFont (uiFont (fonts::small));
        g.drawText (TRANS ("EQ -> Shaper, left to right. Drag a tab to reorder."),
                    stagesLabelArea.withTrimmedLeft (104), juce::Justification::centredLeft);
    }

    // Ties the selected tab to the panel it opens.
    g.setColour (palette::accent());
    g.fillRect (stageArea.withHeight (2));
}

void GabberKickEditor::fitTo (juce::Rectangle<int> area, int bar)
{
    const bool scrolls = area.getHeight() < getMinHeightFor (area.getWidth());
    const auto width = area.getWidth() - (scrolls ? bar : 0);
    setSize (width, juce::jmax (getMinHeightFor (width), area.getHeight()));
}

int GabberKickEditor::getMinHeightFor (int width) const
{
    if (! isFoldedAt (width))
        return minHeight;

    const int inner = width - margin * 2;
    return PresetBar::height + margin * 2 + rowHeight + gap + getFoldedSourceHeight (inner) + gap
             + stagesLabelHeight + tabHeight + stagePanel->getFoldedHeight (inner) + gap + getFoldedOutputHeight();
}

int GabberKickEditor::getFoldedSourceHeight (int width) const
{
    return 6 + titleHeight + 2 * (foldedGraphHeight + gap) + sourceKnobs->getHeightFor (width - 16);
}

int GabberKickEditor::getFoldedOutputHeight() const
{
    return 6 + titleHeight + 70 + gap + juce::jmax (outputKnobs->getPreferredHeight(), foldedRowHeight * 2 + 4);
}

void GabberKickEditor::layOutFolded (juce::Rectangle<int> area)
{
    sourceArea = area.removeFromTop (getFoldedSourceHeight (area.getWidth()));
    {
        auto inner = sourceArea.reduced (8, 3);
        inner.removeFromTop (titleHeight);

        for (auto* graph : { pitchGraph.get(), ampGraph.get() })
        {
            graph->setBounds (inner.removeFromTop (foldedGraphHeight));
            inner.removeFromTop (gap);
        }

        sourceKnobs->setBounds (inner);
    }
    area.removeFromTop (gap);

    stagesLabelArea = area.removeFromTop (stagesLabelHeight);
    stageTabs->setBounds (area.removeFromTop (tabHeight));
    stageArea = area.removeFromTop (stagePanel->getFoldedHeight (area.getWidth()));
    stagePanel->setBounds (stageArea);
    noStages.setBounds (stageArea);
    area.removeFromTop (gap);

    outputArea = area.removeFromTop (getFoldedOutputHeight());
    {
        auto inner = outputArea.reduced (8, 3);
        inner.removeFromTop (titleHeight);
        waveform->setBounds (inner.removeFromTop (70));
        inner.removeFromTop (gap);
        outputKnobs->setBounds (inner.removeFromLeft (90));
        inner.removeFromLeft (gap);
        normalize.setBounds (inner.removeFromTop (foldedRowHeight));
        inner.removeFromTop (4);
        exportButton.setBounds (inner.removeFromTop (foldedRowHeight));
    }
}

void GabberKickEditor::resized()
{
    auto area = getLocalBounds();
    layOutPresetBar (area);
    area.reduce (margin, margin);

    auto top = area.removeFromTop (rowHeight);
    hit.setBounds (top.removeFromLeft (70));
    status.setBounds (top);
    area.removeFromTop (gap);

    if (isFoldedAt (getWidth()))
        return layOutFolded (area);

    const auto extra = juce::jmax (0, getHeight() - minHeight);
    const auto extraSource = extra * 3 / 10, extraOutput = extra * 2 / 10;

    sourceArea = area.removeFromTop (sourceHeight + extraSource);
    {
        auto inner = sourceArea.reduced (8, 3);
        inner.removeFromTop (titleHeight);
        auto knobs = inner.removeFromRight (sourceKnobsWidth);
        pitchGraph->setBounds (inner.removeFromLeft ((inner.getWidth() - gap) / 2));
        inner.removeFromLeft (gap);
        ampGraph->setBounds (inner);
        sourceKnobs->setBounds (knobs.withTrimmedLeft (gap));
    }
    area.removeFromTop (gap);

    stagesLabelArea = area.removeFromTop (stagesLabelHeight);
    stageTabs->setBounds (area.removeFromTop (tabHeight));
    stageArea = area.removeFromTop (stageHeight + extra - extraSource - extraOutput);
    stagePanel->setBounds (stageArea);
    noStages.setBounds (stageArea);
    area.removeFromTop (gap);

    outputArea = area.removeFromTop (outputHeight + extraOutput);
    {
        auto inner = outputArea.reduced (8, 3);
        inner.removeFromTop (titleHeight);
        auto controls = inner.removeFromRight (sourceKnobsWidth);
        waveform->setBounds (inner);
        controls.removeFromLeft (gap);
        outputKnobs->setBounds (controls.removeFromLeft (70));
        normalize.setBounds (controls.removeFromTop (rowHeight));
        controls.removeFromTop (4);
        exportButton.setBounds (controls.removeFromTop (rowHeight));
    }
}

void GabberKickEditor::Graph::paint (juce::Graphics& g)
{
    const auto plot = getPlot();

    g.setColour (juce::Colour (dimText));
    g.setFont (uiFont (fonts::small));
    g.drawText (title, getLocalBounds().removeFromTop (headerHeight), juce::Justification::centredLeft);

    g.setColour (juce::Colour (plotColour));
    g.fillRect (plot);

    g.setColour (juce::Colour (gridColour));

    for (int i = 1; i < 4; ++i)
    {
        g.drawVerticalLine ((int) (plot.getX() + plot.getWidth() * (float) i / 4.0f), plot.getY(), plot.getBottom());
        g.drawHorizontalLine ((int) (plot.getY() + plot.getHeight() * (float) i / 4.0f), plot.getX(), plot.getRight());
    }

    if (showDiagonal)
        g.drawLine ({ plot.getBottomLeft(), plot.getTopRight() });

    {
        juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (plot.toNearestInt());

        if (getCurves)
        {
            for (const auto& curve : getCurves())
            {
                juce::Path path;
                const int steps = juce::jmax (2, (int) plot.getWidth() / 2);

                for (int i = 0; i <= steps; ++i)
                {
                    const auto x = (double) i / steps;
                    const auto px = plot.getX() + (float) x * plot.getWidth();
                    const auto py = plot.getY() + (float) juce::jlimit (-0.2, 1.2, curve.y (x)) * plot.getHeight();

                    if (i == 0)
                        path.startNewSubPath (px, py);
                    else
                        path.lineTo (px, py);
                }

                g.setColour (curve.colour);
                g.strokePath (path, juce::PathStrokeType (1.5f));
            }
        }
    }

    g.setFont (uiFont (fonts::small));

    if (getHandles)
    {
        for (const auto& handle : getHandles())
        {
            const auto p = toScreen (handle.x, handle.y);
            g.setColour (handle.colour);
            g.fillEllipse (juce::Rectangle<float> (9.0f, 9.0f).withCentre (p));

            if (handle.label.isNotEmpty())
            {
                auto box = juce::Rectangle<float> (110.0f, 12.0f).withCentre (p.translated (0.0f, p.y < plot.getY() + 20.0f ? 13.0f : -13.0f));
                box.setX (juce::jlimit (plot.getX(), juce::jmax (plot.getX(), plot.getRight() - box.getWidth()), box.getX()));
                g.drawText (handle.label, box, juce::Justification::centred);
            }
        }
    }

    g.setColour (juce::Colour (dimText));

    for (int i = 0; i < axis.size(); ++i)
    {
        const auto cx = plot.getX() + plot.getWidth() * (float) i / (float) juce::jmax (1, axis.size() - 1);
        auto box = juce::Rectangle<float> (50.0f, (float) axisHeight).withCentre ({ cx, plot.getBottom() + (float) axisHeight / 2.0f });
        box.setX (juce::jlimit (0.0f, (float) getWidth() - box.getWidth(), box.getX()));
        const auto justify = i == 0 ? juce::Justification::centredLeft
                                    : i == axis.size() - 1 ? juce::Justification::centredRight
                                                           : juce::Justification::centred;
        g.drawText (axis[i], box, justify);
    }
}

void GabberKickEditor::Graph::mouseDown (const juce::MouseEvent& e)
{
    active = -1;

    if (! getHandles)
        return;

    auto best = 14.0f;
    const auto handles = getHandles();

    for (int i = 0; i < (int) handles.size(); ++i)
    {
        const auto d = toScreen (handles[(size_t) i].x, handles[(size_t) i].y).getDistanceFrom (e.position);

        if (d < best)
        {
            best = d;
            active = i;
        }
    }
}

void GabberKickEditor::Graph::mouseDrag (const juce::MouseEvent& e)
{
    if (active < 0 || ! onDrag)
        return;

    const auto plot = getPlot();
    onDrag (active,
            juce::jlimit (0.0, 1.0, (double) ((e.position.x - plot.getX()) / plot.getWidth())),
            juce::jlimit (0.0, 1.0, (double) ((e.position.y - plot.getY()) / plot.getHeight())));
}

juce::Rectangle<float> GabberKickEditor::Graph::getPlot() const
{
    return getLocalBounds().withTrimmedTop (headerHeight).withTrimmedBottom (axisHeight)
                           .reduced (1, 0).toFloat();
}

juce::Point<float> GabberKickEditor::Graph::toScreen (double x, double y) const
{
    const auto plot = getPlot();
    return { plot.getX() + (float) x * plot.getWidth(), plot.getY() + (float) y * plot.getHeight() };
}

GabberKickEditor::PatchKnob::PatchKnob (const juce::String& knobName, double minimum, double maximum, double interval,
           const juce::String& suffix, double defaultValue,
           std::function<double()> getter, std::function<void (double)> setter)
    : Knob (knobName, KnobSize::small), get (std::move (getter)), set (std::move (setter))
{
    dial.setRange (minimum, maximum, interval);
    dial.setTextValueSuffix (suffix);
    dial.setDoubleClickReturnValue (true, defaultValue);
    dial.setBipolar (minimum < 0.0 && maximum > 0.0);
    dial.onDragEnd = [this] { updateLabel(); };
    dial.onValueChange = [this]
    {
        if (isRefreshing)
            return;

        set (dial.getValue());
        updateLabel();
    };

    refresh();
}

void GabberKickEditor::PatchKnob::refresh()
{
    if (dial.isMouseButtonDown())
        return;

    const juce::ScopedValueSetter<bool> svs (isRefreshing, true);
    dial.setValue (get(), juce::dontSendNotification);

    if (dial.isMouseOver())
        updateLabel();
}

std::unique_ptr<KnobSection> GabberKickEditor::makeSection()
{
    auto section = std::make_unique<KnobSection> (juce::String());
    section->setCentred (true);
    section->setDrawsBackground (false);
    return section;
}

GabberKickEditor::StagePanel::StagePanel (GabberKickEditor& editorToUse) : editor (editorToUse)
{
    enabled.setClickingTogglesState (true);
    enabled.onClick = [this]
    {
        const auto on = enabled.getToggleState();
        change ([on] (Stage& s) { s.enabled = on; });
    };

    up.onClick = [this] { swapWith (index - 1); };
    down.onClick = [this] { swapWith (index + 1); };
    up.setTooltip (TRANS ("Move this stage earlier in the chain"));
    down.setTooltip (TRANS ("Move this stage later in the chain"));
    duplicate.onClick = [this]
    {
        const auto i = index;
        editor.edit ([i] (Patch& p)
        {
            if (i < (int) p.stages.size())
                p.stages.insert (p.stages.begin() + i + 1, Stage (p.stages[(size_t) i]));
        });
        editor.selectStage (i + 1);
    };
    remove.onClick = [this]
    {
        const auto i = index;
        editor.edit ([i] (Patch& p)
        {
            if (i < (int) p.stages.size())
                p.stages.erase (p.stages.begin() + i);
        });
        editor.selectStage (i);
    };

    for (auto* button : { &enabled, &up, &down, &duplicate, &remove })
        addAndMakeVisible (*button);

    shape.setJustificationType (juce::Justification::centredLeft);

    for (int i = 0; i < gabber::numShapes; ++i)
        shape.addItem (gabber::getShapeName ((Shape) i), i + 1);

    shape.onChange = [this]
    {
        if (isRefreshing)
            return;

        const auto picked = (Shape) (shape.getSelectedId() - 1);
        change ([picked] (Stage& s) { s.shape = picked; s.points = gabber::getShapePoints (picked); });
    };
    addAndMakeVisible (shape);

    buildEq();
    buildShaper();
    refresh();
}

void GabberKickEditor::StagePanel::refresh()
{
    const auto stage = read();
    const juce::ScopedValueSetter<bool> svs (isRefreshing, true);

    enabled.setToggleState (stage.enabled, juce::dontSendNotification);
    enabled.setButtonText (stage.enabled ? "On" : "Off");
    shape.setSelectedId ((int) stage.shape + 1, juce::dontSendNotification);
    up.setEnabled (index > 0);
    down.setEnabled (index < editor.getStageCount() - 1);
    eqKnobs->refresh();
    shaperKnobs->refresh();
    eq.repaint();
    curve.repaint();
    repaint();
}

void GabberKickEditor::StagePanel::paint (juce::Graphics& g)
{
    if (! read().enabled)
        g.fillAll (juce::Colour (0x66232327));
}

int GabberKickEditor::StagePanel::getFoldedHeight (int width) const
{
    return 6 + 2 * (foldedRowHeight + 4) + 2 * (foldedGraphHeight + gap) + shaperKnobs->getHeightFor (width - 16);
}

void GabberKickEditor::StagePanel::resized()
{
    auto area = getLocalBounds().reduced (8, 3);

    if (isFoldedAt (getWidth() + margin * 2))
    {
        auto buttons = area.removeFromTop (foldedRowHeight);
        enabled.setBounds (buttons.removeFromLeft (38));
        buttons.removeFromLeft (4);
        up.setBounds (buttons.removeFromLeft (32));
        buttons.removeFromLeft (4);
        down.setBounds (buttons.removeFromLeft (32));
        buttons.removeFromLeft (4);
        duplicate.setBounds (buttons.removeFromLeft (buttons.getWidth() * 11 / 20));
        buttons.removeFromLeft (4);
        remove.setBounds (buttons);
        area.removeFromTop (4);
        shape.setBounds (area.removeFromTop (foldedRowHeight));
        area.removeFromTop (4);

        auto top = area.removeFromTop (foldedGraphHeight);
        eqKnobs->setBounds (top.removeFromRight (52));
        eq.setBounds (top);
        area.removeFromTop (gap);
        curve.setBounds (area.removeFromTop (foldedGraphHeight));
        area.removeFromTop (gap);
        shaperKnobs->setBounds (area);
        return;
    }

    auto head = area.removeFromTop (20);

    enabled.setBounds (head.removeFromLeft (38));
    head.removeFromLeft (4);
    up.setBounds (head.removeFromLeft (26));
    head.removeFromLeft (2);
    down.setBounds (head.removeFromLeft (26));
    head.removeFromLeft (2);
    duplicate.setBounds (head.removeFromLeft (70));
    head.removeFromLeft (2);
    remove.setBounds (head.removeFromLeft (56));
    shape.setBounds (head.removeFromRight (120));
    area.removeFromTop (2);

    auto left = area.removeFromLeft ((area.getWidth() - gap) / 2);
    area.removeFromLeft (gap);
    eqKnobs->setBounds (left.removeFromRight (52));
    eq.setBounds (left);
    shaperKnobs->setBounds (area.removeFromRight (136));
    curve.setBounds (area);
}

GabberKickEditor::Stage GabberKickEditor::StagePanel::read() const
{
    const auto patch = editor.readPatch();
    return index < (int) patch.stages.size() ? patch.stages[(size_t) index] : Stage();
}

void GabberKickEditor::StagePanel::change (std::function<void (Stage&)> apply)
{
    const auto i = index;
    editor.edit ([i, applyToStage = std::move (apply)] (Patch& p)
    {
        if (i < (int) p.stages.size())
            applyToStage (p.stages[(size_t) i]);
    });
}

void GabberKickEditor::StagePanel::swapWith (int other)
{
    const auto i = index;
    editor.edit ([i, other] (Patch& p)
    {
        if (other >= 0 && other < (int) p.stages.size() && i < (int) p.stages.size())
            std::swap (p.stages[(size_t) i], p.stages[(size_t) other]);
    });
    editor.selectStage (other);
}

void GabberKickEditor::StagePanel::buildEq()
{
    eq.title = "DYNAMIC EQ  start / end";
    eq.axis = { "20", "110", "600", "3.3k", "18k" };
    eq.getCurves = [this]
    {
        const auto s = read();

        auto response = [q = s.q] (double hz, double gain)
        {
            return std::function<double (double)> ([=] (double x)
            {
                return 0.5 - gabber::getEqResponseDb (toHz (x), hz, gain, q) / 48.0;
            });
        };

        return std::vector<Graph::Curve> { { response (s.startFreq, s.startGain), palette::accent() },
                                           { response (s.endFreq, s.endGain), juce::Colour (endColour) } };
    };
    eq.getHandles = [this]
    {
        const auto s = read();
        auto label = [] (double hz, double db)
        {
            return juce::String (juce::roundToInt (hz)) + " Hz / " + juce::String (db, 1) + " dB";
        };

        return std::vector<Graph::Handle>
        {
            { toPlotX (s.startFreq), 0.5 - s.startGain / 48.0, palette::accent(), label (s.startFreq, s.startGain) },
            { toPlotX (s.endFreq), 0.5 - s.endGain / 48.0, juce::Colour (endColour), label (s.endFreq, s.endGain) }
        };
    };
    eq.onDrag = [this] (int handle, double x, double y)
    {
        change ([=] (Stage& s)
        {
            (handle == 0 ? s.startFreq : s.endFreq) = toHz (x);
            (handle == 0 ? s.startGain : s.endGain) = (0.5 - y) * 48.0;
        });
    };
    addAndMakeVisible (eq);

    eqKnobs = editor.makeSection();
    eqKnobs->addKnob (std::make_unique<PatchKnob> ("Q", 0.2, 10.0, 0.1, "", 1.0,
                                                   [this] { return read().q; },
                                                   [this] (double v) { change ([v] (Stage& s) { s.q = v; }); }));
    addAndMakeVisible (*eqKnobs);
}

void GabberKickEditor::StagePanel::buildShaper()
{
    curve.title = "FREE CURVE  input -> output";
    curve.axis = { "-1", "0", "+1" };
    curve.showDiagonal = true;
    curve.getCurves = [this]
    {
        const auto points = read().points;

        return std::vector<Graph::Curve>
        {
            { [points] (double x) { return (1.0 - gabber::evaluateCurve (points, 2.0 * x - 1.0)) / 2.0; },
              palette::accent() }
        };
    };
    curve.getHandles = [this]
    {
        std::vector<Graph::Handle> handles;

        for (const auto& point : read().points)
            handles.push_back ({ (point.x + 1.0) / 2.0, (1.0 - point.y) / 2.0, palette::accent(), {} });

        return handles;
    };
    curve.onDrag = [this] (int handle, double x, double y)
    {
        change ([=] (Stage& s)
        {
            if (handle >= (int) s.points.size())
                return;

            auto& point = s.points[(size_t) handle];
            point.y = 1.0 - 2.0 * y;

            // The two end points pin the curve's span: they move up
            // and down only, and the rest stay in order between them.
            if (handle > 0 && handle < (int) s.points.size() - 1)
                point.x = juce::jlimit (s.points[(size_t) handle - 1].x + 0.025,
                                        s.points[(size_t) handle + 1].x - 0.025, 2.0 * x - 1.0);
        });
    };
    addAndMakeVisible (curve);

    shaperKnobs = editor.makeSection();

    auto knob = [this] (const char* name, double lo, double hi, double step, const char* suffix, double def,
                        double Stage::* field, double scale)
    {
        shaperKnobs->addKnob (std::make_unique<PatchKnob> (name, lo, hi, step, suffix, def,
            [this, field, scale] { return read().*field * scale; },
            [this, field, scale] (double v) { change ([=] (Stage& s) { s.*field = v / scale; }); }));
    };

    knob ("Drive", -12.0, 36.0, 0.5, " dB", 12.0, &Stage::drive, 1.0);
    knob ("Mix", 0.0, 100.0, 1.0, " %", 85.0, &Stage::mix, 100.0);
    knob ("Out", -24.0, 12.0, 0.5, " dB", -3.0, &Stage::output, 1.0);
    addAndMakeVisible (*shaperKnobs);
}

GabberKickEditor::StageTabs::StageTabs (GabberKickEditor& editorToUse) : editor (editorToUse)
{
    setRepaintsOnMouseActivity (true);
    setTooltip (TRANS ("Click to edit a stage, drag to change its place in the chain"));
}

void GabberKickEditor::StageTabs::paint (juce::Graphics& g)
{
    const auto stages = editor.readPatch().stages;
    const auto count = (int) stages.size();
    const auto hover = isMouseOver() ? tabAt (getMouseXYRelative().x, count) : none;
    const auto tabWidth = getTabWidth (count);

    g.setFont (uiFont (fonts::small + 1.0f, juce::Font::bold));

    auto drawTab = [&] (int tab, juce::Rectangle<int> area, const juce::String& text, bool on)
    {
        const auto selected = tab == editor.selectedStage;
        juce::Path shape;
        shape.addRoundedRectangle ((float) area.getX(), (float) area.getY(), (float) area.getWidth(),
                                   (float) area.getHeight(), 4.0f, 4.0f, true, true, false, false);

        g.setColour (selected ? palette::accent().withAlpha (on ? 1.0f : 0.55f)
                              : juce::Colour (tab == hover ? 0xff555562 : 0xff414149));
        g.fillPath (shape);
        g.setColour (selected ? palette::inkOn (palette::accent(), juce::Colour (0xff232327))
                              : juce::Colour (0xfff0f0f4).withAlpha (on ? 1.0f : 0.45f));
        g.drawText (text, area, juce::Justification::centred);
    };

    auto labelFor = [tabWidth] (int i)
    {
        return (tabWidth >= minWidthForWord ? "Stage " : "") + juce::String (i + 1);
    };

    for (int i = 0; i < count; ++i)
        if (! (dragActive && i == dragged))
            drawTab (i, getTabArea (i, tabWidth), labelFor (i), stages[(size_t) i].enabled);

    // The "+" is the way to a second stage, so it reads as a button.
    const auto plusArea = getTabArea (count, tabWidth).withWidth (plusWidth).reduced (0, 2).translated (0, 2);
    g.setColour (palette::accent().withAlpha (hover == plus ? 1.0f : 0.75f));
    g.drawRoundedRectangle (plusArea.toFloat().reduced (0.5f), 4.0f, 1.0f);
    g.setFont (uiFont (fonts::small + 4.0f, juce::Font::bold));
    g.drawText ("+", plusArea, juce::Justification::centred);
    g.setFont (uiFont (fonts::small + 1.0f, juce::Font::bold));

    // The tab in hand, over the others, under the mouse.
    if (dragActive && juce::isPositiveAndBelow (dragged, count))
        drawTab (dragged,
                 getTabArea (dragged, tabWidth)
                     .withX (juce::jlimit (0, (count - 1) * (tabWidth + tabGap), dragX)),
                 labelFor (dragged), stages[(size_t) dragged].enabled);
}

void GabberKickEditor::StageTabs::mouseDown (const juce::MouseEvent& e)
{
    const auto count = editor.getStageCount();
    const auto tab = tabAt (e.x, count);

    dragged = none;
    dragActive = false;

    if (tab == plus)
    {
        editor.edit ([] (Patch& p) { p.stages.push_back (gabber::makeStage()); });
        editor.selectStage (count);
    }
    else if (tab != none)
    {
        editor.selectStage (tab);
        dragged = tab;
        grabOffset = e.x - getTabArea (tab, getTabWidth (count)).getX();
    }
}

void GabberKickEditor::StageTabs::mouseDrag (const juce::MouseEvent& e)
{
    if (dragged == none || (! dragActive && std::abs (e.getDistanceFromDragStartX()) < dragThreshold))
        return;

    dragActive = true;
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    dragX = e.x - grabOffset;

    const auto count = editor.getStageCount();
    const auto step = getTabWidth (count) + tabGap;
    const auto dropAt = juce::jlimit (0, juce::jmax (0, count - 1), (dragX + step / 2) / step);

    if (dropAt != dragged)
    {
        editor.moveStage (dragged, dropAt);
        dragged = dropAt;
    }

    repaint();
}

void GabberKickEditor::StageTabs::mouseUp (const juce::MouseEvent&)
{
    dragged = none;
    dragActive = false;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    repaint();
}

int GabberKickEditor::StageTabs::getTabWidth (int count) const
{
    return count == 0 ? maxTabWidth
                      : juce::jlimit (16, maxTabWidth, (getWidth() - plusWidth) / count - tabGap);
}

juce::Rectangle<int> GabberKickEditor::StageTabs::getTabArea (int i, int tabWidth) const
{
    return { i * (tabWidth + tabGap), 0, tabWidth, getHeight() };
}

int GabberKickEditor::StageTabs::tabAt (int x, int count) const
{
    const auto tabWidth = getTabWidth (count);

    for (int i = 0; i < count; ++i)
        if (getTabArea (i, tabWidth).getHorizontalRange().contains (x))
            return i;

    return getTabArea (count, tabWidth).withWidth (plusWidth).getHorizontalRange().contains (x) ? plus : none;
}

void GabberKickEditor::Waveform::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (plotColour));

    const auto kick = editor.getPlugin() != nullptr ? editor.getPlugin()->getRenderedKick() : nullptr;

    if (kick == nullptr || kick->samples.empty())
        return;

    const auto middle = (float) getHeight() * 0.5f;
    const auto scale = (float) getHeight() * 0.48f;
    const auto size = kick->samples.size();

    g.setColour (palette::accent());

    for (int x = 0; x < getWidth(); ++x)
    {
        const auto from = (size_t) x * size / (size_t) getWidth();
        const auto to = juce::jmax (from + 1, (size_t) (x + 1) * size / (size_t) getWidth());

        auto lo = 0.0f, hi = 0.0f;

        for (auto i = from; i < to && i < size; ++i)
        {
            lo = juce::jmin (lo, kick->samples[i]);
            hi = juce::jmax (hi, kick->samples[i]);
        }

        g.drawVerticalLine (x, middle - hi * scale, juce::jmax (middle - hi * scale + 1.0f, middle - lo * scale));
    }
}

GabberKickEditor::Patch GabberKickEditor::readPatch() const
{
    if (auto* k = getPlugin())
        return k->getPatch();

    return {};
}

void GabberKickEditor::edit (const std::function<void (Patch&)>& apply)
{
    if (auto* k = getPlugin())
    {
        auto patch = k->getPatch();
        apply (patch);
        k->setPatch (patch);
    }
}

void GabberKickEditor::buildSource()
{
    pitchGraph = std::make_unique<Graph>();
    pitchGraph->title = "PITCH  Hz / ms";
    pitchGraph->axis = { "0", "30", "60", "90", "120 ms" };
    pitchGraph->getCurves = [this]
    {
        const auto p = readPatch();

        return std::vector<Graph::Curve>
        {
            { [p] (double x) { return 1.0 - (p.base + p.sweep * std::exp (-x * 0.12 / p.pitchDecay)) / 800.0; },
              palette::accent() }
        };
    };
    pitchGraph->getHandles = [this]
    {
        const auto p = readPatch();
        const auto c = palette::accent();

        return std::vector<Graph::Handle>
        {
            { 0.0, 1.0 - (p.base + p.sweep) / 800.0, c, juce::String (juce::roundToInt (p.base + p.sweep)) + " Hz" },
            { p.pitchDecay / 0.12, 1.0 - (p.base + p.sweep / std::exp (1.0)) / 800.0, c,
              juce::String (juce::roundToInt (p.pitchDecay * 1000.0)) + " ms" },
            { 1.0, 1.0 - p.base / 800.0, c, juce::String (juce::roundToInt (p.base)) + " Hz" }
        };
    };
    pitchGraph->onDrag = [this] (int handle, double x, double y)
    {
        edit ([=] (Patch& p)
        {
            const auto hz = (1.0 - y) * 800.0;

            if (handle == 0)      p.sweep = juce::jlimit (0.0, 700.0, hz - p.base);
            else if (handle == 1) p.pitchDecay = juce::jlimit (0.002, 0.1, x * 0.12);
            else                  p.base = juce::jlimit (25.0, 120.0, hz);
        });
    };
    addAndMakeVisible (*pitchGraph);

    ampGraph = std::make_unique<Graph>();
    ampGraph->title = "AMPLITUDE  attack / length";
    ampGraph->axis = { "0", "75", "300", "675", "1200 ms" };
    ampGraph->getCurves = [this]
    {
        const auto p = readPatch();

        return std::vector<Graph::Curve>
        {
            { [p] (double x)
              {
                  const auto t = x * x * 1.2;
                  return t > p.duration ? 1.0
                                        : 1.0 - std::sin (juce::jmin (1.0, t / juce::jmax (0.00001, p.attack)) * juce::MathConstants<double>::halfPi)
                                                  * std::exp (-5.0 * t / p.duration);
              },
              palette::accent() }
        };
    };
    ampGraph->getHandles = [this]
    {
        const auto p = readPatch();
        const auto c = palette::accent();

        return std::vector<Graph::Handle>
        {
            { std::sqrt (p.attack / 1.2), 0.0, c, juce::String (p.attack * 1000.0, 1) + " ms" },
            { std::sqrt (p.duration / 1.2), 1.0, c, juce::String (juce::roundToInt (p.duration * 1000.0)) + " ms" }
        };
    };
    ampGraph->onDrag = [this] (int handle, double x, double)
    {
        edit ([=] (Patch& p)
        {
            if (handle == 0)
                p.attack = juce::jlimit (0.0, 0.01, x * x * 1.2);
            else
                p.duration = juce::jlimit (0.2, 1.2, x * x * 1.2);
        });
    };
    addAndMakeVisible (*ampGraph);

    sourceKnobs = makeSection();

    auto knob = [this] (const char* name, double lo, double hi, double step, const char* suffix, double def, double Patch::* field)
    {
        sourceKnobs->addKnob (std::make_unique<PatchKnob> (name, lo, hi, step, suffix, def,
            [this, field] { return readPatch().*field; },
            [this, field] (double v) { edit ([=] (Patch& p) { p.*field = v; }); }));
    };

    knob ("Tune", 25.0, 120.0, 0.5, " Hz", 55.0, &Patch::base);
    knob ("Click", 0.0, 1.0, 0.01, "", 0.22, &Patch::click);
    knob ("Noise", 0.0, 1.0, 0.01, "", 0.12, &Patch::noise);
    addAndMakeVisible (*sourceKnobs);
}

void GabberKickEditor::buildOutput()
{
    waveform = std::make_unique<Waveform> (*this);
    addAndMakeVisible (*waveform);

    outputKnobs = makeSection();
    outputKnobs->addKnob (std::make_unique<PatchKnob> ("Output", -24.0, 12.0, 0.5, " dB", 0.0,
        [this] { return readPatch().gain; },
        [this] (double v) { edit ([v] (Patch& p) { p.gain = v; }); }));
    addAndMakeVisible (*outputKnobs);

    normalize.setTooltip (TRANS ("Normalize the kick's peak to -1 dBFS"));
    normalize.onClick = [this]
    {
        const auto on = normalize.getToggleState();
        edit ([on] (Patch& p) { p.normalize = on; });
    };
    addAndMakeVisible (normalize);

    exportButton.onClick = [this] { exportWav(); };
    addAndMakeVisible (exportButton);
}

void GabberKickEditor::exportWav()
{
    auto* k = getPlugin();

    if (k == nullptr)
        return;

    const auto kick = k->getRenderedKick();

    if (kick == nullptr || kick->samples.empty())
        return;

    auto write = [kick] (const juce::File& file)
    {
        if (file == juce::File())
            return false;

        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();

        if (stream == nullptr)
            return false;

        juce::WavAudioFormat format;
        auto writer = format.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (kick->sampleRate)
                                                                                  .withNumChannels (1)
                                                                                  .withBitsPerSample (16));

        if (writer == nullptr)
            return false;

        const float* channels[] { kick->samples.data() };
        return writer->writeFromFloatArrays (channels, 1, (int) kick->samples.size());
    };

    // The iPad writes into the app's own folder and says where (AppFiles.h).
    if (appfiles::writesIntoDocuments)
    {
        const auto file = appfiles::freshChild (appfiles::exports(), "gabber-kick", ".wav");

        if (write (file))
            showNativeMessage (juce::MessageBoxIconType::InfoIcon, TRANS ("Exported"),
                               TRANS ("Saved to <place>").replace ("<place>", appfiles::describe (file)));
        return;
    }

    chooser = std::make_unique<juce::FileChooser> (TRANS ("Export kick"), juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                                                      .getChildFile ("gabber-kick.wav"), "*.wav");

    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [write] (const juce::FileChooser& fc) { write (fc.getResult()); });
}

void GabberKickEditor::moveStage (int from, int to)
{
    edit ([from, to] (Patch& p)
    {
        const auto size = (int) p.stages.size();

        if (from == to || ! juce::isPositiveAndBelow (from, size) || ! juce::isPositiveAndBelow (to, size))
            return;

        auto stage = std::move (p.stages[(size_t) from]);
        p.stages.erase (p.stages.begin() + from);
        p.stages.insert (p.stages.begin() + to, std::move (stage));
    });

    selectStage (to);
}

void GabberKickEditor::selectStage (int index)
{
    const auto count = getStageCount();

    selectedStage = juce::jlimit (0, juce::jmax (0, count - 1), index);
    stagePanel->setVisible (count > 0);
    noStages.setVisible (count == 0);
    stagePanel->setIndex (selectedStage);
    stageTabs->repaint();
}

void GabberKickEditor::refreshFromPlugin (plugins::GabberKickTarget& k)
{
    if (const auto revision = k.getPatchRevision(); revision != seenRevision)
    {
        seenRevision = revision;

        // Also what catches a preset landing with fewer stages than the
        // selected tab.
        selectStage (selectedStage);

        sourceKnobs->refresh();
        outputKnobs->refresh();
        pitchGraph->repaint();
        ampGraph->repaint();
        normalize.setToggleState (readPatch().normalize, juce::dontSendNotification);
    }

    if (const auto kick = k.getRenderedKick(); kick != seenKick)
    {
        seenKick = kick;
        waveform->repaint();

        if (kick != nullptr)
        {
            status.setText (kick->limited ? "PEAK PROTECTED - GAIN REDUCED"
                                          : "Peak " + juce::String (juce::Decibels::gainToDecibels (kick->peak), 1) + " dBFS",
                            juce::dontSendNotification);
        }
    }
}

} // namespace carve::app
