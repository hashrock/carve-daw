#include "EffectGraphs.h"

#include <memory>
#include <optional>
#include <vector>

#include "AudioDevices.h"
#include "Fonts.h"
#include "DuckerGraph.h"
#include "EffectWindowLayout.h"
#include "EqualiserGraph.h"
#include "InstrumentFxPanels.h"
#include "../plugins/BuiltinEffects.h"
#include "../plugins/EffectTypes.h"

namespace carve::app
{

namespace
{
    const juce::Colour background { 0xff1c1c20 };
    const juce::Colour grid { 0xff32323a };
    const juce::Colour gridZero { 0xff4a4a54 };
    const juce::Colour text { 0xff8a8a94 };
} // namespace

//==============================================================================
namespace
{
    // What the meters cover. Overtop's threshold goes down to -60dB, and a
    // little headroom above zero keeps a hot band from pinning silently.
    constexpr float minLevelDb = -66.0f;
    constexpr float maxLevelDb = 6.0f;

    const char* bandNames[] { "LOW", "MID", "HIGH" };

    // dB per repaint the meter is allowed to fall. At 30Hz that is a 45dB/s
    // decay: slow enough to read a transient, fast enough to follow a part.
    constexpr float meterDecayDb = 1.5f;
} // namespace

OvertopGraph::OvertopGraph (plugins::PluginRef ref, std::function<bool()> isActiveTest)
    : plugin (std::move (ref)), isActive (std::move (isActiveTest))
{
    startTimerHz (30);
}

juce::Rectangle<float> OvertopGraph::plotArea() const
{
    // Room down the right for the dB scale, and along the bottom for the band
    // names.
    return getLocalBounds().toFloat().reduced (8.0f, 6.0f)
                                     .withTrimmedRight (36.0f)
                                     .withTrimmedBottom (16.0f);
}

juce::Rectangle<float> OvertopGraph::columnFor (int band) const
{
    const auto area = plotArea();
    const auto width = area.getWidth() / 3.0f;
    return area.withWidth (width).translated (width * (float) band, 0.0f).reduced (10.0f, 0.0f);
}

float OvertopGraph::levelToY (float db) const
{
    const auto area = plotArea();
    const auto proportion = (juce::jlimit (minLevelDb, maxLevelDb, db) - minLevelDb)
                             / (maxLevelDb - minLevelDb);
    return area.getBottom() - area.getHeight() * proportion;
}

float OvertopGraph::yToLevel (float y) const
{
    const auto area = plotArea();
    const auto proportion = juce::jlimit (0.0f, 1.0f, (area.getBottom() - y) / area.getHeight());
    return minLevelDb + proportion * (maxLevelDb - minLevelDb);
}

void OvertopGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);

    const auto area = plotArea();

    g.setFont (uiFont (fonts::small));

    for (float db : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f, -60.0f })
    {
        const auto y = levelToY (db);
        g.setColour (juce::exactlyEqual (db, 0.0f) ? gridZero : grid);
        g.drawHorizontalLine ((int) y, area.getX(), area.getRight());

        g.setColour (text);
        g.drawText (juce::String ((int) db),
                    juce::Rectangle<float> (area.getRight() + 2.0f, y - 8.0f, 34.0f, 16.0f),
                    juce::Justification::centredLeft);
    }

    if (plugin == nullptr)
        return;

    const auto thresholdDb = plugin->thresholdDb != nullptr ? plugin->thresholdDb->getCurrentValue() : -30.0f;
    const auto thresholdY = levelToY (thresholdDb);

    for (int band = 0; band < 3; ++band)
    {
        const auto column = columnFor (band);
        const auto levelY = levelToY (shownLevelDb[(size_t) band]);

        g.setColour (juce::Colour (0xff26262c));
        g.fillRect (column.withTop (area.getY()));

        // The bar: up to the threshold in one colour, past it in another --
        // the two halves of what this effect does.
        const auto boosting = shownGainDb[(size_t) band] > 0.05f;
        const auto reducing = shownGainDb[(size_t) band] < -0.05f;

        g.setColour (boosting ? juce::Colour (0xff6fb7c9)
                   : reducing ? juce::Colour (0xffe0a24f)
                              : juce::Colour (0xff7a7a84));
        g.fillRect (column.withTop (levelY));

        // What it is being given, as a mark above (a boost) or below (a
        // reduction) the top of the bar.
        if (boosting || reducing)
        {
            const auto gainY = levelToY (shownLevelDb[(size_t) band] + shownGainDb[(size_t) band]);

            g.setColour (juce::Colours::white.withAlpha (0.75f));
            g.drawHorizontalLine ((int) gainY, column.getX(), column.getRight());

            g.setFont (uiFont (fonts::small));
            g.drawText ((shownGainDb[(size_t) band] > 0.0f ? "+" : "")
                         + juce::String (shownGainDb[(size_t) band], 1),
                        column.withY (gainY - 17.0f).withHeight (16.0f),
                        juce::Justification::centred);
        }

        g.setColour (text);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (bandNames[band], column.withY (area.getBottom()).withHeight (16.0f),
                    juce::Justification::centred);
    }

    // The threshold, across all three: one setting, one line.
    g.setColour (juce::Colour (0xffd8d8dc));
    g.drawHorizontalLine ((int) thresholdY, area.getX() - 2.0f, area.getRight() + 2.0f);

    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText (juce::String (thresholdDb, 1) + " dB",
                juce::Rectangle<float> (area.getX(), thresholdY - 17.0f, 74.0f, 16.0f),
                juce::Justification::centredLeft);

    // A grip, so it looks like the draggable thing it is.
    g.fillRect (juce::Rectangle<float> (10.0f, 3.0f).withCentre ({ area.getRight() - 4.0f, thresholdY }));
}

void OvertopGraph::mouseDown (const juce::MouseEvent& e)
{
    if (plugin == nullptr || plugin->thresholdDb == nullptr)
        return;

    // Anywhere in the plot: the line is thin, and there is nothing else here
    // to grab.
    draggingThreshold = plotArea().expanded (4.0f).contains (e.position);

    if (draggingThreshold)
        mouseDrag (e);
}

void OvertopGraph::mouseDrag (const juce::MouseEvent& e)
{
    if (! draggingThreshold || plugin == nullptr || plugin->thresholdDb == nullptr)
        return;

    const auto range = plugin->thresholdDb->getValueRange();
    plugin->thresholdDb->setParameter (juce::jlimit (range.getStart(), range.getEnd(),
                                                     yToLevel (e.position.y)),
                                       juce::sendNotification);
    repaint();
}

void OvertopGraph::mouseUp (const juce::MouseEvent&)
{
    draggingThreshold = false;
}

void OvertopGraph::timerCallback()
{
    if (plugin == nullptr)
    {
        setEnabled (false);
        stopTimer();
        return;
    }

    // A bypassed plugin is not called at all, so its last reading would
    // otherwise sit there.
    const auto live = isActive == nullptr || isActive();

    for (int band = 0; band < 3; ++band)
    {
        const auto level = live ? plugin->getBandLevelDb (band) : minLevelDb;
        shownLevelDb[(size_t) band] = juce::jmax (level, shownLevelDb[(size_t) band] - meterDecayDb);
        shownGainDb[(size_t) band] = live ? plugin->getBandGainDb (band) : 0.0f;
    }

    repaint();
}

//==============================================================================
// The imager's width across the spectrum: none below the crossover (Mono
// Below), Width above it, with the crossover's slope between. One handle --
// across for the crossover, up and down for the width.
class StereoImagerGraph : public graphs::HandleGraph,
                          private juce::Timer
{
public:
    static constexpr int preferredHeight = 130;

    explicit StereoImagerGraph (plugins::PluginRef ref) : plugin (std::move (ref))
    {
        setTooltip (TRANS ("Drag across for Mono Below (to the far left for off), up and down for Width"));
        startTimerHz (15);
    }

protected:
    static constexpr double lowHz = 20.0, highHz = 20000.0;
    static constexpr float maxWidth = 200.0f;

    plugins::StereoImagerTarget* get() const  { return plugin.get(); }

    juce::Rectangle<float> getPlotArea() const override  { return getLocalBounds().toFloat().reduced (6.0f, 4.0f).withTrimmedBottom (14.0f); }

    float xFor (double hz) const
    {
        const auto p = getPlotArea();
        return p.getX() + p.getWidth() * (float) (std::log (juce::jlimit (lowHz, highHz, hz) / lowHz) / std::log (highHz / lowHz));
    }

    double hzFor (float x) const
    {
        const auto p = getPlotArea();
        return lowHz * std::pow (highHz / lowHz, juce::jlimit (0.0, 1.0, (double) ((x - p.getX()) / p.getWidth())));
    }

    float yFor (float widthPercent) const
    {
        const auto p = getPlotArea();
        return juce::jmap (juce::jlimit (0.0f, maxWidth, widthPercent), 0.0f, maxWidth, p.getBottom() - 2.0f, p.getY() + 4.0f);
    }

    void paintPlot (juce::Graphics& g, juce::Rectangle<float> p) override
    {
        graphs::drawGuide (g, { p.getX(), yFor (100.0f), p.getRight(), yFor (100.0f) }, "100%");

        for (double hz : { 100.0, 1000.0, 10000.0 })
            graphs::drawGuide (g, { xFor (hz), p.getY(), xFor (hz), p.getBottom() });

        auto* imager = get();
        if (imager == nullptr)
            return;

        const auto width = imager->width->getCurrentValue();
        const auto cutoff = imager->monoBelow->getCurrentValue();
        const bool mono = cutoff > plugins::StereoImagerTarget::monoOff + 0.5f;

        juce::Path widthCurve;
        for (float x = p.getX(); x <= p.getRight(); x += 2.0f)
        {
            const auto ratio = hzFor (x) / juce::jmax (1.0f, cutoff);
            const auto r4 = ratio * ratio * ratio * ratio;
            const auto w = mono ? (float) (r4 / (1.0 + r4)) * width : width;   // an LR4 high-pass's magnitude
            if (x <= p.getX()) widthCurve.startNewSubPath (x, yFor (w)); else widthCurve.lineTo (x, yFor (w));
        }

        juce::Path fill (widthCurve);
        fill.lineTo (p.getRight(), p.getBottom());
        fill.lineTo (p.getX(), p.getBottom());
        fill.closeSubPath();
        g.setColour (juce::Colour (graphs::colours::violet).withAlpha (0.18f));
        g.fillPath (fill);
        g.setColour (juce::Colour (graphs::colours::violet));
        g.strokePath (widthCurve, juce::PathStrokeType (2.0f));
    }

    void paintOverlay (juce::Graphics& g, juce::Rectangle<float> p) override
    {
        g.setFont (uiFont (fonts::small));
        g.setColour (juce::Colour (graphs::colours::faint));

        for (auto [hz, label] : { std::pair { 100.0, "100" }, std::pair { 1000.0, "1k" }, std::pair { 10000.0, "10k Hz" } })
            g.drawText (label, juce::Rectangle<float> (50.0f, 14.0f).withCentre ({ xFor (hz), p.getBottom() + 8.0f }),
                        juce::Justification::centred);

        g.drawText (TRANS ("stereo width by frequency"), p.reduced (6.0f, 3.0f), juce::Justification::topLeft);
    }

    std::vector<Handle> getHandles() override
    {
        auto* imager = get();
        if (imager == nullptr)
            return {};

        const auto cutoff = imager->monoBelow->getCurrentValue();
        return { { { xFor (cutoff), yFor (imager->width->getCurrentValue()) }, juce::Colour (graphs::colours::violet),
                   "Width " + imager->width->getCurrentValueAsStringWithLabel(),
                   "mono below " + imager->monoBelow->getCurrentValueAsStringWithLabel(),
                   cutoff <= plugins::StereoImagerTarget::monoOff + 0.5f } };
    }

    int handleForEmptyClick (juce::Point<float>) override  { return 0; }

    void beginDrag (int) override
    {
        if (auto* imager = get())
        {
            imager->width->parameterChangeGestureBegin();
            imager->monoBelow->parameterChangeGestureBegin();
        }
    }

    void dragHandle (int, juce::Point<float> position, juce::Point<float>) override
    {
        auto* imager = get();
        if (imager == nullptr)
            return;

        const auto p = getPlotArea();
        const auto w = juce::jmap (position.y, p.getBottom() - 2.0f, p.getY() + 4.0f, 0.0f, maxWidth);
        imager->width->setParameter (juce::jlimit (0.0f, maxWidth, std::round (w)), juce::sendNotification);

        const auto hz = (float) hzFor (position.x);
        imager->monoBelow->setParameter (hz < 25.0f ? plugins::StereoImagerTarget::monoOff : juce::jmin (500.0f, std::round (hz)),
                                         juce::sendNotification);
    }

    void endDrag (int) override
    {
        if (auto* imager = get())
        {
            imager->width->parameterChangeGestureEnd();
            imager->monoBelow->parameterChangeGestureEnd();
        }
    }

    void resetHandle (int) override
    {
        if (auto* imager = get())
        {
            imager->width->setParameter (100.0f, juce::sendNotification);
            imager->monoBelow->setParameter (plugins::StereoImagerTarget::monoOff, juce::sendNotification);
        }
    }

private:
    void timerCallback() override  { repaint(); }

    HeldTarget<plugins::StereoImagerTarget> plugin;
};

//==============================================================================
namespace
{
    // One row per effect type with a picture.
    struct GraphRow
    {
        juce::String pluginType;
        std::function<EffectGraph (const plugins::PluginRef&, const EffectGraphContext&)> make;
    };

    EffectGraph duckerGraph (const plugins::PluginRef& ref, const EffectGraphContext& context)
    {
        auto ducker = std::make_shared<plugins::DuckerTarget> (ref);
        DuckerGraph::Source source { ducker->depth, ducker->attack, ducker->hold,
                                     ducker->release, ducker->sync, ducker->curve };

        source.isAlive = [ducker] { return ducker->isInSong(); };
        source.triggerName = [context] { return context.triggerName != nullptr ? context.triggerName() : juce::String(); };
        source.secondsSinceTrigger = [ducker] { return ducker->getSecondsSinceTrigger(); };
        source.secondsPerBeat = [context] { return context.secondsPerBeat != nullptr ? context.secondsPerBeat() : 0.5; };

        return { std::make_unique<DuckerGraph> (std::move (source)), DuckerGraph::preferredHeight };
    }

    // One of the handles a preview's picture draws, on one of the effect's
    // parameters, through the same calls a knob makes (EngineKnobParameter):
    // a gesture, then the value. None for an index the effect does not have.
    PreviewHandle handleOn (const std::shared_ptr<plugins::EffectTarget>& target, int index, bool asGain = false)
    {
        PreviewHandle handle;
        if (index < 0 || (size_t) index >= target->getNumParameters())
            return handle;

        // The picture's unit from the parameter's, and back.
        const auto toShown = [asGain] (float v) { return asGain ? juce::Decibels::gainToDecibels (v) : v; };
        const auto fromShown = [asGain] (float v) { return asGain ? juce::Decibels::decibelsToGain (v) : v; };
        const auto parameter = [target, index]() -> plugins::Parameter& { return target->getParameter ((size_t) index); };

        const auto range = parameter().getValueRange();
        handle.minimum = toShown (range.getStart());
        handle.maximum = toShown (range.getEnd());
        handle.value = [parameter, toShown] { return toShown (parameter().getCurrentValue()); };
        handle.setValue = [parameter, fromShown] (float v)
        {
            auto& p = parameter();
            const auto r = p.getValueRange();
            p.setParameter (juce::jlimit (r.getStart(), r.getEnd(), fromShown (v)), juce::sendNotification);
        };
        handle.beginGesture = [parameter] { parameter().parameterChangeGestureBegin(); };
        handle.endGesture = [parameter] { parameter().parameterChangeGestureEnd(); };
        handle.defaultValue = [parameter, toShown]() -> std::optional<float>
        {
            if (const auto d = parameter().getDefaultValue())
                return toShown (*d);
            return std::nullopt;
        };
        handle.valueText = [parameter] { return parameter().getCurrentValueAsStringWithLabel(); };
        return handle;
    }

    // The effect's settings as they are now, in its kernel's order.
    PreviewParameters valuesOf (const std::shared_ptr<plugins::EffectTarget>& target)
    {
        return [target]
        {
            std::vector<float> current (target->getNumParameters());
            for (size_t i = 0; i < current.size(); ++i)
                current[i] = target->getParameter (i).getCurrentValue();
            return current;
        };
    }

    // The handles a dynamics preview draws, on the parameters its type's
    // row names (plugins::PreviewHandleIndices).
    DynamicsHandles dynamicsHandles (const std::shared_ptr<plugins::EffectTarget>& target,
                                     const plugins::PreviewHandleIndices& indices)
    {
        DynamicsHandles made;
        made.isAvailable = [target] { return target->isInSong(); };

        made.threshold = handleOn (target, indices.threshold, indices.thresholdIsGain);
        made.attack = handleOn (target, indices.attack);
        made.release = handleOn (target, indices.release);
        if (indices.detectorGain >= 0)
            made.detectorGainDb = handleOn (target, indices.detectorGain).value;
        return made;
    }

    EffectGraph equaliserGraph (const plugins::PluginRef& ref, const EffectGraphContext& context)
    {
        using K = kernels::effects::Equaliser;
        auto target = std::make_shared<plugins::EffectTarget> (ref);
        EqualiserSettings settings;
        for (size_t i = 0; i < settings.bands.size(); ++i)
        {
            const auto first = (int) i * 3;   // each band's three in a row
            settings.bands[i] = { handleOn (target, first + K::lowFreq), handleOn (target, first + K::lowGain),
                                  handleOn (target, first + K::lowQ),
                                  handleOn (target, K::duckParameter ((int) i, K::duckOn)),
                                  handleOn (target, K::duckParameter ((int) i, K::duckRange)) };
        }
        settings.values = valuesOf (target);
        settings.sampleRate = [] { return AudioDevices::currentSampleRate(); };
        settings.isAvailable = [target] { return target->isInSong(); };
        settings.feed = context.preview;

        auto graph = std::make_unique<EqualiserGraph> (std::move (settings));
        const auto* row = plugins::findBuiltEffectDescriptor (ref.state["type"].toString());
        if (context.preview == nullptr || row == nullptr || row->makePreviewer == nullptr)
            return { std::move (graph), EqualiserGraph::curveHeight };
        graph->setSpectrogram (std::make_unique<SpectrogramPreview> (context.preview, row->makePreviewer()));
        return { std::move (graph), EqualiserGraph::preferredHeight };
    }

    const std::vector<GraphRow>& getGraphTable()
    {
        static const std::vector<GraphRow> table
        {
            { plugins::StereoImagerTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext&)
              { return EffectGraph { std::make_unique<StereoImagerGraph> (ref), StereoImagerGraph::preferredHeight }; } },
            { plugins::EqualiserTarget::xmlTypeName, equaliserGraph },
            { plugins::OvertopTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext& context)
              { return EffectGraph { std::make_unique<OvertopGraph> (ref, context.isActive), OvertopGraph::preferredHeight }; } },

            // Only its curve: what it does over time is the preview's to show.
            { plugins::BusCompressorTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext&)
              {
                  auto bus = std::make_shared<plugins::BusCompressorTarget> (ref);
                  EffectGraph graph;
                  graph.beside = std::make_unique<CompressorCurve<plugins::BusCompressorTarget>> (
                      *bus, [bus] { return bus->isInSong(); });
                  graph.besideWidth = compressorCurveWidth;
                  return graph;
              } },

            { plugins::DuckerTarget::xmlTypeName, duckerGraph },
        };

        return table;
    }
} // namespace

EffectGraph createEffectGraph (const plugins::PluginRef& ref, EffectGraphContext context)
{
    const auto type = ref.state["type"].toString();

    EffectGraph graph;
    for (const auto& row : getGraphTable())
        if (row.pluginType == type)
            graph = row.make (ref, context);

    // A type that previews gets its picture of what is ahead (a dynamics
    // effect, besides the one its row drew), under the strip that picks the
    // track to show beside it and says that it is Foresight.
    const auto* effect = plugins::findBuiltEffectDescriptor (type);
    if (context.preview == nullptr || effect == nullptr || effect->preview == plugins::EffectPreviewKind::none
        || effect->makePreviewer == nullptr)
        return graph;

    const auto previewed = [&context, effect] (std::unique_ptr<juce::Component> picture, int height, std::shared_ptr<void> owned)
    {
        // An EQ's curve is there without what is ahead; a dynamics picture
        // is nothing else.
        auto* eq = dynamic_cast<EqualiserGraph*> (picture.get());
        auto* dynamics = dynamic_cast<DynamicsPreviewGraph*> (picture.get());
        auto made = std::make_unique<PreviewedGraph> (std::move (picture), context.preview, effect->preview);
        auto* strip = made.get();
        if (eq != nullptr)
        {
            strip->setHeights (height, EqualiserGraph::curveHeight, [eq] (bool on) { eq->showSpectrogram (on); });
            strip->needsTrack = [eq, feed = context.preview] { return feed->canHaveSidechain() && eq->anyDucks(); };
        }
        else
        {
            strip->setHeights (height, 0);
        }
        strip->onWorking = [eq, dynamics] (bool working)
        {
            if (eq != nullptr)
                eq->setWorking (working);
            if (dynamics != nullptr)
                dynamics->setWorking (working);
        };
        strip->setOn (context.foresight);
        strip->onTurned = context.keepForesight;
        return EffectGraph { std::move (made), strip->getWantedHeight(), std::move (owned), strip };
    };

    if (effect->preview != plugins::EffectPreviewKind::dynamics)
        return graph ? previewed (std::move (graph.component), graph.height, std::move (graph.owned)) : std::move (graph);

    auto target = std::make_shared<plugins::EffectTarget> (ref);
    auto dynamics = std::make_unique<DynamicsPreviewGraph> (valuesOf (target), context.preview, effect->makePreviewer());
    auto height = DynamicsPreviewGraph::preferredHeight;
    if (effect->previewBands.empty())
    {
        dynamics->setHandles (dynamicsHandles (target, effect->previewHandles));
    }
    else
    {
        std::vector<DynamicsBand> bands;
        for (const auto& band : effect->previewBands)
        {
            const auto sidechain = handleOn (target, band.sidechainSwitch).value;
            bands.push_back ({ band.name, band.band, dynamicsHandles (target, band.handles),
                               sidechain == nullptr ? std::function<bool()>() : [sidechain] { return sidechain() >= 0.5f; } });
        }
        dynamics->setBands (std::move (bands));
        height += DynamicsPreviewGraph::bandRowHeight;
    }
    auto preview = previewed (std::move (dynamics), height, target);

    // Its row draws nothing above the parameters (the Bus Compressor's curve
    // is beside them), so the preview is the one picture there.
    jassert (! graph);
    preview.beside = std::move (graph.beside);
    preview.besideWidth = graph.besideWidth;
    return preview;
}

} // namespace carve::app
