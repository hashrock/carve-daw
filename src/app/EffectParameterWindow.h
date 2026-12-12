#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "AudioDevices.h"
#include "Fonts.h"
#include "EffectGraphs.h"
#include "KnobPanel.h"
#include "LayoutPage.h"
#include "ParameterRows.h"
#include "PresetManager.h"
#include "../plugins/EditorLayouts.h"
#include "../plugins/GainReduction.h"
#include "../plugins/MeteredCompressorPlugin.h"
#include "TouchUi.h"

namespace te = tracktion;

namespace carve::app
{

// A generic editor for one of Carve's plugins: one slider per parameter.
//
// Carve's plugins are not juce::AudioProcessors, so PluginEditorWindow's
// GenericAudioProcessorEditor is not an option for them -- but they do publish
// named parameters with real ranges and value strings, which is enough to build
// the same thing by hand. Without it a compressor could only ever be inserted
// at its defaults.
//
// A move is an edit of the song, like the rest of the mixer's: the parameter
// writes the effect's tree in the model through the song's history, and the
// sync has the plugin follow (plugins::Parameter, sync/PluginBinding.h).
//
// The 4OSC editor is the same rows in a structured layout; this one stays a
// flat list, which is all the parameter list of an effect really is.
class EffectParameterPanel : public juce::Component,
                             private juce::Timer
{
public:
    explicit EffectParameterPanel (te::Plugin& pluginToEdit)
        : plugin (pluginToEdit)
    {
        if (auto* bound = dynamic_cast<plugins::ModelBound*> (&pluginToEdit))
            for (size_t i = 0; i < bound->getNumParameters(); ++i)
                rows.push_back (std::make_unique<ParameterSliderRow> (
                                    bound->getParameter (i), [this] { return plugin != nullptr; }));

        for (auto& row : rows)
            addAndMakeVisible (*row);

        setSize (width, juce::jmax (rowHeight, (int) rows.size() * rowHeight));
        startTimerHz (15);
    }

    static constexpr int width = 320;
    static constexpr int rowHeight = EditorRow::height;

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff232327));

        if (rows.empty())
        {
            g.setColour (juce::Colour (0xff9a9aa4));
            g.setFont (uiFont (fonts::normal));
            g.drawText (TRANS ("This effect has no editable parameters."),
                        getLocalBounds(), juce::Justification::centred);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds();

        for (auto& row : rows)
            row->setBounds (area.removeFromTop (rowHeight));
    }

private:
    void timerCallback() override
    {
        if (plugin == nullptr)
        {
            // EditSync deleted the plugin under us; the window is about to be
            // closed, so stop touching anything until it is.
            setEnabled (false);
            stopTimer();
            return;
        }

        for (auto& row : rows)
            row->refresh();
    }

    te::SafeSelectable<te::Plugin> plugin;
    std::vector<std::unique_ptr<ParameterSliderRow>> rows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectParameterPanel)
};

// An effect whose editor is a layout table (plugins/EditorLayouts): the same
// knobs, menus and graphs the web playground draws from that table, in place
// of the slider list. Its parameters are the plugin's in table order, which
// is the order KernelPlugin adds them in.
//
// Without `withGraphs` the table's graphs are left out: the window has a
// richer picture of the same thing above (createEffectGraph: the EQ's
// handles, a history behind the transfer curve), and one is enough.
class EffectLayoutPanel : public juce::Component,
                          private juce::Timer
{
public:
    EffectLayoutPanel (te::Plugin& pluginToEdit, const kernels::layout::EditorLayout& layout, bool withGraphs = true)
        : plugin (pluginToEdit),
          page (layout, makeParameters (pluginToEdit, layout, withGraphs))
    {
        addAndMakeVisible (page);
        setSize (juce::jmax (EffectParameterPanel::width, page.getPreferredWidth()), page.getPreferredHeight());
        startTimerHz (15);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff232327));
    }

    void resized() override
    {
        page.setBounds (getLocalBounds());
    }

private:
    std::shared_ptr<LayoutParameters> makeParameters (te::Plugin& p, const kernels::layout::EditorLayout& layout, bool withGraphs)
    {
        // A layout is only ever a Carve plugin's (plugins/EditorLayouts).
        auto* bound = dynamic_cast<plugins::ModelBound*> (&p);
        jassert (bound != nullptr);
        auto parameters = std::make_shared<EngineLayoutParameters> (
            [bound] (int index) -> plugins::Parameter& { return bound->getParameter ((size_t) index); },
            [this, bound] { return bound != nullptr && plugin != nullptr; });

        // No graph source: getGraph says no, and the page leaves the box out.
        if (! withGraphs)
            return parameters;

        // The rate playback runs at, which the plugin is prepared for.
        parameters->setGraphSource (layout, [] { return AudioDevices::currentSampleRate(); });
        return parameters;
    }

    void timerCallback() override
    {
        if (plugin == nullptr)
        {
            setEnabled (false);
            stopTimer();
            return;
        }

        page.refresh();
    }

    te::SafeSelectable<te::Plugin> plugin;
    LayoutPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectLayoutPanel)
};

// The gain-reduction meter, for the effects that pull a level down and say by
// how much (the compressor and the limiter): a bar growing leftwards from 0dB,
// laid out like a parameter row so it reads as part of the same list.
//
// Polled on its own timer rather than through the panel's refresh: a meter
// wants to move at a rate a slider list has no reason to repaint at. The
// plugin publishes one atomic float per block, so a tick costs a load and a
// repaint. Fall-off is applied here, not in the plugin: the reading is per
// block and would flicker at the block rate otherwise.
class GainReductionMeter : public juce::Component,
                           private juce::Timer
{
public:
    // Two references to the same object: one to know whether it is still
    // alive and enabled, one to read from. The interface is not a Selectable,
    // so it cannot answer the first question itself.
    GainReductionMeter (te::Plugin& pluginToWatch, plugins::GainReductionSource& sourceToRead)
        : plugin (pluginToWatch), source (&sourceToRead)
    {
        setInterceptsMouseClicks (false, false);
        startTimerHz (30);
    }

    static constexpr int height = EditorRow::height;

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().reduced (6, 2);

        g.setColour (juce::Colour (0xffd8d8dc));
        g.setFont (uiFont (EditorRow::rowFontHeight));
        g.drawText ("Reduction", area.removeFromLeft (nameWidth), juce::Justification::centredLeft);

        auto valueArea = area.removeFromRight (valueWidth);
        g.setColour (juce::Colour (0xff9a9aa4));
        g.drawText (juce::String (-shownDb, 1) + " dB", valueArea, juce::Justification::centredRight);

        const auto track = area.reduced (4, 0).toFloat();
        auto bar = track.reduced (0.0f, 6.0f);
        g.setColour (juce::Colour (0xff1c1c20));
        g.fillRect (bar);

        // 0dB sits at the right, so the bar reaches left as the compressor
        // bites -- the direction every hardware reduction meter swings.
        const auto proportion = juce::jlimit (0.0f, 1.0f, shownDb / rangeDb);
        g.setColour (juce::Colour (0xffe0a24f));
        g.fillRect (bar.removeFromRight (bar.getWidth() * proportion));

        // Ticks every 6dB above the bar, so a reading has a scale.
        g.setColour (juce::Colour (0xff707078));

        for (float db = 6.0f; db < rangeDb; db += 6.0f)
            g.drawVerticalLine ((int) (track.getRight() - track.getWidth() * (db / rangeDb)),
                                track.getY() + 1.0f, track.getY() + 5.0f);
    }

private:
    static constexpr int nameWidth = 100;    // as ParameterSliderRow lays out
    static constexpr int valueWidth = 64;
    static constexpr float rangeDb = 24.0f;

    // dB per tick: at 30Hz a 30dB/s fall, slow enough to read a transient.
    static constexpr float decayDb = 1.0f;

    void timerCallback() override
    {
        // EditSync can delete the plugin under an open window; a bypassed one
        // is not called at all, so its last reading would otherwise stick.
        const auto live = plugin != nullptr && plugin->isEnabled()
                            ? -source->getGainReductionDb()
                            : 0.0f;

        shownDb = juce::jmax (live, shownDb - decayDb);
        repaint();
    }

    te::SafeSelectable<te::Plugin> plugin;
    plugins::GainReductionSource* source = nullptr;
    float shownDb = 0.0f;   // magnitude, so the maths above reads as a level

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GainReductionMeter)
};

// What the sidechain picker needs to know and do. Supplied by the owner for
// effects that have a sidechain input (the compressor); the window itself
// knows nothing about generators or the model.
struct SidechainPicker
{
    // {generatorId, display name}, in mixer order.
    std::vector<std::pair<juce::String, juce::String>> sources;
    juce::String currentSourceId;
    std::function<void (const juce::String&)> onSourceChanged;   // empty = none

    // What the rows say: "<prefix><name>", and the row for none. The
    // compressor's are the defaults; the Ducker names its trigger instead.
    juce::String prefix = "Sidechain: ";
    juce::String noneText = "Sidechain: none";
};

// The panel above in a floating window, matching PluginEditorWindow's
// behaviour so the mixer can own both through one pointer.
class EffectParameterWindow : public juce::DocumentWindow
{
public:
    EffectParameterWindow (te::Plugin& plugin, std::function<void()> onCloseCallback,
                           std::optional<SidechainPicker> sidechainPicker = std::nullopt)
        : juce::DocumentWindow (plugin.getName(),
                                juce::Colour (0xff232327),
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          content (plugin, std::move (sidechainPicker))
    {
        const auto panelHeight = juce::jlimit (60, maxHeight, content.getPanelHeight());

        const auto width = content.getPanelWidth();
        content.setSize (width, panelHeight + PresetBar::height + content.getExtraRowsHeight());

        setContentNonOwned (&content, true);
        useSystemTitleBar (*this);
        setResizable (true, false);
        setResizeLimits (width, 60 + PresetBar::height,
                         width, maxHeight + PresetBar::height + content.getExtraRowsHeight());
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // owner destroys this window (deferred)
    }

private:
    static constexpr int maxHeight = 620;

    // The preset strip has to stay put while the parameters scroll, so the
    // viewport is a child here rather than the window's content itself.
    class Content : public juce::Component
    {
    public:
        Content (te::Plugin& plugin, std::optional<SidechainPicker> picker)
            : presetBar (plugin)
        {
            if (picker)
            {
                sidechain = std::move (picker);

                sidechainBox = std::make_unique<juce::ComboBox>();
                sidechainBox->addItem (sidechain->noneText, 1);

                int itemId = 2, selected = 1;

                for (const auto& [id, name] : sidechain->sources)
                {
                    sidechainBox->addItem (sidechain->prefix + name, itemId);
                    if (id == sidechain->currentSourceId)
                        selected = itemId;
                    ++itemId;
                }

                sidechainBox->setSelectedId (selected, juce::dontSendNotification);
                sidechainBox->onChange = [this]
                {
                    const auto index = sidechainBox->getSelectedId() - 2;
                    const auto& sources = sidechain->sources;

                    if (sidechain->onSourceChanged)
                        sidechain->onSourceChanged (index >= 0 && index < (int) sources.size()
                                                        ? sources[(size_t) index].first
                                                        : juce::String());
                };

                addAndMakeVisible (*sidechainBox);
            }

            if (auto* reduction = dynamic_cast<plugins::GainReductionSource*> (&plugin))
            {
                meter = std::make_unique<GainReductionMeter> (plugin, *reduction);
                addAndMakeVisible (*meter);
            }

            // A picture for the few that say what they do better as one: the
            // ones a user drags, or that show a live meter or history (the
            // EQ's handles, the Bus Compressor's history, the Ducker's shape,
            // the Stereo Imager's and Overtop's meters), which a layout's
            // graphs do not do. Under it the editor a type's layout table
            // describes, or else a slider list. Where there is a picture, the
            // table's own graphs are left out: the picture draws the same
            // thing, and more.
            std::unique_ptr<juce::Component> panel;

            graph = createEffectGraph (plugin);

            if (graph)
                addAndMakeVisible (*graph.component);

            if (const auto* layout = plugins::findEditorLayout (plugin.getPluginType()))
                panel = std::make_unique<EffectLayoutPanel> (plugin, *layout, ! graph);
            else
                panel = std::make_unique<EffectParameterPanel> (plugin);

            panelHeight = panel->getHeight();
            panelWidth = panel->getWidth();

            viewport.setViewedComponent (panel.release(), true);
            viewport.setScrollBarsShown (true, false);

            addAndMakeVisible (presetBar);
            addAndMakeVisible (viewport);
        }

        int getPanelHeight() const  { return panelHeight; }
        int getPanelWidth() const   { return panelWidth; }
        int getExtraRowsHeight() const
        {
            return (sidechainBox != nullptr ? sidechainRowHeight : 0)
                 + (meter != nullptr ? GainReductionMeter::height : 0)
                 + graph.height;
        }

        static constexpr int sidechainRowHeight = 28;

        void resized() override
        {
            auto area = getLocalBounds();
            presetBar.setBounds (area.removeFromTop (PresetBar::height));

            if (sidechainBox != nullptr)
                sidechainBox->setBounds (area.removeFromTop (sidechainRowHeight).reduced (6, 3));

            if (graph)
                graph.component->setBounds (area.removeFromTop (graph.height));

            if (meter != nullptr)
                meter->setBounds (area.removeFromTop (GainReductionMeter::height));

            viewport.setBounds (area);

            // The panel is as tall as its parameter list; only the viewport
            // follows the window.
            if (auto* panel = viewport.getViewedComponent())
                panel->setSize (viewport.getMaximumVisibleWidth(), panel->getHeight());
        }

    private:
        PresetBar presetBar;
        std::optional<SidechainPicker> sidechain;
        std::unique_ptr<juce::ComboBox> sidechainBox;
        std::unique_ptr<GainReductionMeter> meter;
        EffectGraph graph;
        juce::Viewport viewport;
        int panelHeight = 0, panelWidth = EffectParameterPanel::width;
    };

    std::function<void()> onClose;
    Content content;
};

} // namespace carve::app
