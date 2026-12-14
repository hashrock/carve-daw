#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "AudioDevices.h"
#include "Fonts.h"
#include "EffectGraphs.h"
#include "EffectWindowLayout.h"
#include "KnobPanel.h"
#include "LayoutPage.h"
#include "ParameterRows.h"
#include "PresetManager.h"
#include "../plugins/EditorLayouts.h"
#include "../plugins/EffectTargets.h"
#include "../plugins/EffectTypes.h"
#include "TouchUi.h"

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
// writes the effect's tree in the model through the song's history, which is
// what carve-core plays from (plugins::Parameter, plugins/EffectTargets.h).
//
// The 4OSC editor is the same rows in a structured layout; this one stays a
// flat list, which is all the parameter list of an effect really is.
class EffectParameterPanel : public juce::Component,
                             private juce::Timer
{
public:
    explicit EffectParameterPanel (plugins::EffectTarget& targetToEdit)
        : target (targetToEdit)
    {
        for (size_t i = 0; i < target.getNumParameters(); ++i)
            rows.push_back (std::make_unique<ParameterSliderRow> (
                                target.getParameter (i), [this] { return target.isInSong(); }));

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
        if (! target.isInSong())
        {
            // The effect left the song under us (an undo, another view); the
            // window is about to be closed, so stop touching anything until
            // it is.
            setEnabled (false);
            stopTimer();
            return;
        }

        for (auto& row : rows)
            row->refresh();
    }

    plugins::EffectTarget& target;
    std::vector<std::unique_ptr<ParameterSliderRow>> rows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectParameterPanel)
};

// An effect whose editor is a layout table (plugins/EditorLayouts): the same
// knobs, menus and graphs the web playground draws from that table, in place
// of the slider list. Its parameters are the target's, in the kernel's table
// order, which is the layout's.
//
// Without `withGraphs` the table's graphs are left out: the window has a
// richer picture of the same thing above (createEffectGraph: the EQ's
// handles, a history behind the transfer curve), and one is enough.
class EffectLayoutPanel : public juce::Component,
                          private juce::Timer
{
public:
    EffectLayoutPanel (plugins::EffectTarget& targetToEdit, const kernels::layout::EditorLayout& layout, bool withGraphs = true)
        : target (targetToEdit),
          page (layout, makeParameters (layout, withGraphs))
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
    std::shared_ptr<LayoutParameters> makeParameters (const kernels::layout::EditorLayout& layout, bool withGraphs)
    {
        auto parameters = std::make_shared<EngineLayoutParameters> (
            [this] (int index) -> plugins::Parameter& { return target.getParameter ((size_t) index); },
            [this] { return target.isInSong(); });

        // No graph source: getGraph says no, and the page leaves the box out.
        if (! withGraphs)
            return parameters;

        // The rate playback runs at, which the kernel is prepared for.
        parameters->setGraphSource (layout, [] { return AudioDevices::currentSampleRate(); });
        return parameters;
    }

    void timerCallback() override
    {
        if (! target.isInSong())
        {
            setEnabled (false);
            stopTimer();
            return;
        }

        page.refresh();
    }

    plugins::EffectTarget& target;
    LayoutPage page;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EffectLayoutPanel)
};

// The gain-reduction meter, for the effects that pull a level down and say by
// how much (the compressor and the limiter): a bar growing leftwards from 0dB,
// laid out like a parameter row so it reads as part of the same list.
//
// Polled on its own timer rather than through the panel's refresh: a meter
// wants to move at a rate a slider list has no reason to repaint at. The
// kernel publishes one atomic float per block in the Shared kept for the
// effect's model id, so a tick costs a load and a repaint. Fall-off is
// applied here, not in the kernel: the reading is per block and would
// flicker at the block rate otherwise.
class GainReductionMeter : public juce::Component,
                           private juce::Timer
{
public:
    // `reading`: the reduction now, in dB (zero or less), as the effect's
    // type table reads it (EffectDescriptor::gainReductionOf). `isActive`:
    // whether the effect is in the song and plays.
    GainReductionMeter (std::function<float()> reading, std::function<bool()> isActiveTest)
        : reductionDb (std::move (reading)), isActive (std::move (isActiveTest))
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
        // The effect can leave the song under an open window; a bypassed one
        // is not run at all, so its last reading would otherwise stick.
        const auto live = isActive() ? -reductionDb() : 0.0f;

        shownDb = juce::jmax (live, shownDb - decayDb);
        repaint();
    }

    std::function<float()> reductionDb;
    std::function<bool()> isActive;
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

// What an effect's window is opened on: the effect's tree in the song, its
// model id and the song's UndoManager (plugins::PluginRef), and what only the
// window's owner knows (whether the effect plays, the Ducker's kick and the
// tempo at the playhead, the sidechain sources).
struct EffectWindowSource
{
    plugins::PluginRef ref;
    EffectGraphContext context;
    std::optional<SidechainPicker> sidechainPicker;
};

// The panel above in a floating window, matching PluginEditorWindow's
// behaviour so the mixer can own both through one pointer.
class EffectParameterWindow : public juce::DocumentWindow
{
public:
    EffectParameterWindow (EffectWindowSource source, std::function<void()> onCloseCallback)
        : EffectParameterWindow (std::make_unique<plugins::EffectTarget> (source.ref), std::move (source),
                                 std::move (onCloseCallback))
    {
    }

    void closeButtonPressed() override
    {
        if (onClose)
            onClose();   // owner destroys this window (deferred)
    }

private:
    // `source` by reference: the public constructor reads its ref for the
    // target in the same call.
    EffectParameterWindow (std::unique_ptr<plugins::EffectTarget> made, EffectWindowSource&& source,
                           std::function<void()> onCloseCallback)
        : juce::DocumentWindow (made->getName(),
                                juce::Colour (0xff232327),
                                juce::DocumentWindow::closeButton),
          onClose (std::move (onCloseCallback)),
          target (std::move (made)),
          content (*target, std::move (source))
    {
        // The title bar and the border before the content: the window is
        // sized to hold the content inside them. On the iPad they are drawn
        // here, taller than JUCE's defaults, and set after the content they
        // took their room out of it -- the knobs ended up a scroll short,
        // under a finger that had to scroll before it could turn one.
        useSystemTitleBar (*this);
        setResizable (true, false);

        const auto panelHeight = juce::jlimit (60, maxHeight, content.getPanelHeight());
        content.setSize (content.getPanelWidth(), panelHeight + PresetBar::height + content.getExtraRowsHeight());

        setContentNonOwned (&content, true);
        updateResizeLimits();
        centreWithSize (getWidth(), getHeight());

        // The picture switched to a taller or shorter view: the window grows
        // or shrinks by as much, the parameters below keeping their room.
        content.onExtraRowsChanged = [this] (int delta)
        {
            updateResizeLimits();
            content.setSize (content.getWidth(), content.getHeight() + delta);

            // Grown past the bottom of the iPad's screen, the window is
            // pulled back on to it, shorter; the picture gives up the height
            // (Content::resized), not the knobs.
            if (isTouchUi)
                if (const auto area = usableScreenArea(); ! area.isEmpty())
                    setBounds (getBounds().constrainedWithin (area));
        };
        setVisible (true);
        toFront (true);
    }

    static constexpr int maxHeight = 620;

    // In the window's own size, which counts its title bar and border: the
    // content's fixed width, and up to its parameters' full height.
    void updateResizeLimits()
    {
        const auto border = getContentComponentBorder();
        const auto width = content.getPanelWidth() + border.getLeftAndRight();
        const auto chrome = PresetBar::height + border.getTopAndBottom();
        setResizeLimits (width, 60 + chrome, width, maxHeight + chrome + content.getExtraRowsHeight());
    }

    // The preset strip has to stay put while the parameters scroll, so the
    // viewport is a child here rather than the window's content itself.
    class Content : public juce::Component,
                    private juce::ComponentListener
    {
    public:
        Content (plugins::EffectTarget& target, EffectWindowSource source)
            : presetBar (target)
        {
            auto& picker = source.sidechainPicker;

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

            // The effects that pull a level down and say by how much, as the
            // type table has it (the compressors and the limiter).
            const auto* row = plugins::findBuiltEffectDescriptor (target.getPluginType());

            if (row != nullptr && row->gainReductionOf != nullptr)
            {
                auto isActive = [&target, active = source.context.isActive]
                {
                    return target.isInSong() && (active == nullptr || active());
                };
                meter = std::make_unique<GainReductionMeter> (row->gainReductionOf (target.getKey()), std::move (isActive));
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

            graph = createEffectGraph (source.ref, source.context);

            if (graph)
            {
                addAndMakeVisible (*graph.component);
                graph.component->addComponentListener (this);
            }

            if (const auto* layout = plugins::findEditorLayout (target.getPluginType()))
                panel = std::make_unique<EffectLayoutPanel> (target, *layout, ! graph);
            else
                panel = std::make_unique<EffectParameterPanel> (target);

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

        // The picture's height changed by this much (it switched views).
        std::function<void (int delta)> onExtraRowsChanged;

        ~Content() override
        {
            if (graph)
                graph.component->removeComponentListener (this);
        }

        void resized() override
        {
            auto area = getLocalBounds();
            presetBar.setBounds (area.removeFromTop (PresetBar::height));

            if (sidechainBox != nullptr)
                sidechainBox->setBounds (area.removeFromTop (sidechainRowHeight).reduced (6, 3));

            if (graph)
            {
                // Short of room (a window the iPad's screen cut down, or one
                // dragged shorter), the picture gives up height before the
                // knobs do.
                const auto meterHeight = meter != nullptr ? GainReductionMeter::height : 0;
                const auto room = area.getHeight() - meterHeight - juce::jmin (panelHeight, maxHeight);
                const auto shown = fittedGraphHeight (graph.height, room, minGraphHeight);
                const juce::ScopedValueSetter<bool> placing (layingOut, true);
                graph.component->setBounds (area.removeFromTop (shown));
            }

            if (meter != nullptr)
                meter->setBounds (area.removeFromTop (GainReductionMeter::height));

            viewport.setBounds (area);

            // The panel is as tall as its parameter list; only the viewport
            // follows the window.
            if (auto* panel = viewport.getViewedComponent())
                panel->setSize (viewport.getMaximumVisibleWidth(), panel->getHeight());
        }

    private:
        void componentMovedOrResized (juce::Component& child, bool, bool wasResized) override
        {
            // Only the picture's own changes of view: not the height
            // resized() gives it.
            if (layingOut || ! wasResized || ! graph || &child != graph.component.get() || child.getHeight() == graph.height)
                return;
            const auto delta = child.getHeight() - graph.height;
            graph.height = child.getHeight();
            if (onExtraRowsChanged != nullptr)
                onExtraRowsChanged (delta);
            resized();
        }

        PresetBar presetBar;
        std::optional<SidechainPicker> sidechain;
        std::unique_ptr<juce::ComboBox> sidechainBox;
        std::unique_ptr<GainReductionMeter> meter;
        EffectGraph graph;
        juce::Viewport viewport;
        int panelHeight = 0, panelWidth = EffectParameterPanel::width;
        bool layingOut = false;

        // The least a picture is cut down to: its plot still a plot.
        static constexpr int minGraphHeight = 120;
    };

    std::function<void()> onClose;

    // What the content edits: declared before it, so it outlives it.
    std::unique_ptr<plugins::EffectTarget> target;
    Content content;
};

} // namespace carve::app
