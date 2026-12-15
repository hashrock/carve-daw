#include "EffectGraphs.h"

#include <memory>
#include <optional>
#include <vector>

#include "AudioDevices.h"
#include "Fonts.h"
#include "DuckerGraph.h"
#include "InstrumentFxPanels.h"
#include "../plugins/BuiltinEffects.h"
#include "../plugins/EffectTypes.h"
#include "kernels/plugin/RustPort.h"

namespace carve::app
{

namespace
{
    // What the plot covers. The gain range is the plugin's own, so a handle
    // dragged to the top is a band at its limit rather than at the edge of a
    // picture that happens to end there.
    constexpr float minHz = 20.0f;
    constexpr float maxHz = 20000.0f;
    constexpr float gainRangeDb = kernels::effects::Equaliser::maxGain;

    // Big enough that the band's number inside it is readable at the app's
    // minimum font size, which is what sets the size of the handle.
    constexpr float handleRadius = 8.5f;
    constexpr float grabRadius = 14.0f;

    const juce::Colour background { 0xff1c1c20 };
    const juce::Colour grid { 0xff32323a };
    const juce::Colour gridZero { 0xff4a4a54 };
    const juce::Colour text { 0xff8a8a94 };
    const juce::Colour curve { 0xffe0a24f };

    // A colour per band, so a handle and the part of the curve it is
    // responsible for read as the same thing.
    const juce::Colour bandColours[] { juce::Colour (0xff6fb7c9), juce::Colour (0xff7fc07f),
                                       juce::Colour (0xffd88fd8), juce::Colour (0xffe0a24f) };
} // namespace

//==============================================================================
EqualiserGraph::EqualiserGraph (plugins::PluginRef ref) : plugin (std::move (ref))
{
    setWantsKeyboardFocus (false);
    // As often as a meter: the spectrum follows the playhead.
    startTimerHz (30);
}

std::vector<PreviewModes::Mode> EqualiserGraph::getPreviewModes() const
{
    return { { "spectrum", TRANS ("Spectrum"), preferredHeight },
             { "spectrogram", TRANS ("Spectrogram"), preferredHeight + SpectrumPreview::spectrogramHeight } };
}

juce::String EqualiserGraph::getPreviewModeSetting() const
{
    return "eqPreviewMode";
}

int EqualiserGraph::getPreviewMode() const
{
    return spectrum != nullptr && spectrum->getMode() == SpectrumPreview::Mode::spectrogram ? 1 : 0;
}

void EqualiserGraph::setPreviewMode (int mode)
{
    if (spectrum == nullptr)
        return;
    spectrum->setMode (mode == 1 ? SpectrumPreview::Mode::spectrogram : SpectrumPreview::Mode::spectrum);
    timerCallback();
}

std::array<EqualiserGraph::Band, 4> EqualiserGraph::bands()
{
    if (plugin == nullptr)
        return {};

    auto band = [this] (const char* name, size_t first)
    {
        return Band { name, plugin->getParameterPtr (first), plugin->getParameterPtr (first + 1), plugin->getParameterPtr (first + 2) };
    };

    return { band ("Low", 0), band ("Mid 1", 3), band ("Mid 2", 6), band ("High", 9) };
}

juce::Rectangle<float> EqualiserGraph::plotArea() const
{
    // Room at the bottom for the frequency labels; a spectrogram below them.
    return getLocalBounds().withHeight (preferredHeight).toFloat().reduced (8.0f, 6.0f).withTrimmedBottom (16.0f);
}

float EqualiserGraph::frequencyToX (float hz) const
{
    const auto area = plotArea();
    const auto proportion = std::log (juce::jlimit (minHz, maxHz, hz) / minHz) / std::log (maxHz / minHz);
    return area.getX() + area.getWidth() * (float) proportion;
}

float EqualiserGraph::xToFrequency (float x) const
{
    const auto area = plotArea();
    const auto proportion = juce::jlimit (0.0f, 1.0f, (x - area.getX()) / area.getWidth());
    return minHz * std::pow (maxHz / minHz, proportion);
}

float EqualiserGraph::gainToY (float db) const
{
    const auto area = plotArea();
    return area.getCentreY() - area.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, db / gainRangeDb);
}

float EqualiserGraph::yToGain (float y) const
{
    const auto area = plotArea();
    return juce::jlimit (-gainRangeDb, gainRangeDb,
                         (area.getCentreY() - y) / (area.getHeight() * 0.5f) * gainRangeDb);
}

int EqualiserGraph::bandAt (juce::Point<float> position) const
{
    if (plugin == nullptr)
        return -1;

    auto self = const_cast<EqualiserGraph*> (this);
    auto closest = -1;
    auto closestDistance = grabRadius;

    const auto all = self->bands();

    for (int i = 0; i < (int) all.size(); ++i)
    {
        if (all[(size_t) i].frequency == nullptr)
            continue;

        const juce::Point<float> handle { frequencyToX (all[(size_t) i].frequency->getCurrentValue()),
                                          gainToY (all[(size_t) i].gain->getCurrentValue()) };

        if (const auto distance = handle.getDistanceFrom (position); distance < closestDistance)
        {
            closestDistance = distance;
            closest = i;
        }
    }

    return closest;
}

//==============================================================================
void EqualiserGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);

    const auto area = plotArea();

    // The decades, plus the thirds inside them: the lines an ear looks for.
    g.setFont (uiFont (fonts::small));

    for (float hz : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f,
                      5000.0f, 10000.0f, 20000.0f })
    {
        const auto x = frequencyToX (hz);
        const auto labelled = juce::exactlyEqual (hz, 100.0f) || juce::exactlyEqual (hz, 1000.0f)
                                  || juce::exactlyEqual (hz, 10000.0f);

        g.setColour (labelled ? gridZero : grid);
        g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
    }
    SpectrumPreview::paintFrequencyLabels (g, area, [this] (float hz) { return frequencyToX (hz); });

    for (float db : { -18.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f, 18.0f })
    {
        g.setColour (juce::exactlyEqual (db, 0.0f) ? gridZero : grid);
        g.drawHorizontalLine ((int) gainToY (db), area.getX(), area.getRight());
    }

    if (plugin == nullptr)
        return;

    // What it hears and makes at the playhead, under the curve; or the bar's
    // spectrogram under the plot.
    if (spectrum != nullptr)
    {
        const auto hzToX = [this] (float hz) { return frequencyToX (hz); };
        if (spectrum->getMode() == SpectrumPreview::Mode::spectrum)
            spectrum->paint (g, area, hzToX);
        else
            spectrum->paintSpectrogram (g, getLocalBounds().toFloat().withTrimmedTop ((float) preferredHeight - 6.0f).reduced (8.0f, 0.0f),
                                        hzToX);
    }

    // The curve, from the same design the filters that are running use.
    const auto values = currentValues();

    const auto sampleRate = juce::jmax (8000.0, AudioDevices::currentSampleRate());

    // A point a pixel, from carve-core's port where the build has it (the
    // code the sound runs), else from the C++ kernel's own design.
    std::vector<float> xs, ys;
    for (float x = area.getX(); x <= area.getRight(); x += 1.0f)
        xs.push_back (xToFrequency (x));

    ys.resize (xs.size());

    if (! kernels::portGraph (kernels::effects::Equaliser::info.xmlTypeName, "response", values, sampleRate, xs, ys))
        for (size_t i = 0; i < xs.size(); ++i)
            ys[i] = kernels::effects::Equaliser::responseDb (values, sampleRate, xs[i]);

    juce::Path path;

    for (size_t i = 0; i < xs.size(); ++i)
    {
        const auto x = area.getX() + (float) i;
        const auto y = gainToY (ys[i]);

        if (juce::exactlyEqual (x, area.getX()))
            path.startNewSubPath (x, y);
        else
            path.lineTo (x, y);
    }

    // Filled down to the zero line, which is what makes a cut read as a cut
    // rather than as a differently-shaped boost.
    {
        auto filled = path;
        filled.lineTo (area.getRight(), gainToY (0.0f));
        filled.lineTo (area.getX(), gainToY (0.0f));
        filled.closeSubPath();

        g.setColour (curve.withAlpha (0.18f));
        g.fillPath (filled);
    }

    g.setColour (curve);
    g.strokePath (path, juce::PathStrokeType (1.6f));

    // The handles.
    const auto all = bands();

    for (int i = 0; i < (int) all.size(); ++i)
    {
        const auto& band = all[(size_t) i];

        if (band.frequency == nullptr)
            continue;

        const juce::Point<float> handle { frequencyToX (band.frequency->getCurrentValue()),
                                          gainToY (band.gain->getCurrentValue()) };
        const auto colour = bandColours[i];
        const auto active = i == draggedBand || i == hoveredBand;

        g.setColour (colour.withAlpha (active ? 0.35f : 0.2f));
        g.fillEllipse (juce::Rectangle<float> (handleRadius * 3.0f, handleRadius * 3.0f).withCentre (handle));

        g.setColour (colour);
        g.fillEllipse (juce::Rectangle<float> (handleRadius * 2.0f, handleRadius * 2.0f).withCentre (handle));

        g.setColour (background);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (juce::String (i + 1),
                    juce::Rectangle<float> (handleRadius * 2.0f, handleRadius * 2.0f).withCentre (handle),
                    juce::Justification::centred);
    }

    // What the pointer is over, spelled out: a handle's position says the
    // frequency and the gain but never the Q.
    if (const auto shown = draggedBand >= 0 ? draggedBand : hoveredBand; shown >= 0)
    {
        const auto& band = all[(size_t) shown];

        if (band.frequency != nullptr)
        {
            const auto hz = band.frequency->getCurrentValue();
            const juce::String description =
                juce::String (band.name) + "   "
                 + (hz < 1000.0f ? juce::String (juce::roundToInt (hz)) + " Hz"
                                 : juce::String (hz * 0.001f, 2) + " kHz")
                 + "   " + juce::String (band.gain->getCurrentValue(), 1) + " dB"
                 + "   Q " + juce::String (band.q->getCurrentValue(), 2);

            g.setColour (bandColours[shown]);
            g.setFont (uiFont (fonts::small));
            g.drawText (description, area.reduced (4.0f, 2.0f), juce::Justification::topLeft);
        }
    }
}

//==============================================================================
void EqualiserGraph::mouseDown (const juce::MouseEvent& e)
{
    draggedBand = bandAt (e.position);
    repaint();
}

void EqualiserGraph::mouseDrag (const juce::MouseEvent& e)
{
    if (draggedBand < 0 || plugin == nullptr)
        return;

    const auto all = bands();
    const auto& band = all[(size_t) draggedBand];

    if (band.frequency == nullptr)
        return;

    band.frequency->setParameter (juce::jlimit (kernels::effects::Equaliser::minFreq,
                                                kernels::effects::Equaliser::maxFreq,
                                                xToFrequency (e.position.x)),
                                  juce::sendNotification);
    band.gain->setParameter (yToGain (e.position.y), juce::sendNotification);
    repaint();
}

void EqualiserGraph::mouseUp (const juce::MouseEvent& e)
{
    draggedBand = -1;
    hoveredBand = bandAt (e.position);
    repaint();
}

void EqualiserGraph::mouseMove (const juce::MouseEvent& e)
{
    if (const auto band = bandAt (e.position); band != hoveredBand)
    {
        hoveredBand = band;
        setMouseCursor (band >= 0 ? juce::MouseCursor::DraggingHandCursor
                                  : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void EqualiserGraph::mouseExit (const juce::MouseEvent&)
{
    hoveredBand = -1;
    repaint();
}

void EqualiserGraph::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (plugin == nullptr)
        return;

    // Flat, which is the one gain nobody wants to hunt for with a mouse.
    if (const auto band = bandAt (e.position); band >= 0)
    {
        bands()[(size_t) band].gain->setParameter (0.0f, juce::sendNotification);
        repaint();
    }
}

void EqualiserGraph::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (plugin == nullptr)
        return;

    const auto band = draggedBand >= 0 ? draggedBand : bandAt (e.position);

    if (band < 0)
        return;

    // Q on the wheel: it is the third dimension of a handle that only has two,
    // and the one a mouse is otherwise no use for.
    auto q = bands()[(size_t) band].q;

    if (q == nullptr)
        return;

    q->setParameter (juce::jlimit (kernels::effects::Equaliser::minQ, kernels::effects::Equaliser::maxQ,
                                   q->getCurrentValue() * (1.0f + wheel.deltaY * 1.5f)),
                     juce::sendNotification);
    repaint();
}

void EqualiserGraph::timerCallback()
{
    if (plugin == nullptr)
    {
        setEnabled (false);
        stopTimer();
        return;
    }

    if (spectrum != nullptr)
        spectrum->update (currentValues());

    // Cheap: the plugin only rebuilds its curve when something moved.
    repaint();
}

std::array<float, kernels::effects::Equaliser::parameters.size()> EqualiserGraph::currentValues()
{
    std::array<float, kernels::effects::Equaliser::parameters.size()> values;
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = plugin->getParameter (i).getCurrentValue();
    return values;
}

void EqualiserGraph::setSpectrum (std::unique_ptr<SpectrumPreview> preview)
{
    spectrum = std::move (preview);
    timerCallback();
}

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

    // The handles a dynamics preview draws, on the parameters its type's
    // row names (plugins::PreviewHandleIndices), through the same calls a
    // knob makes (EngineKnobParameter): a gesture, then the value.
    DynamicsHandles dynamicsHandles (const std::shared_ptr<plugins::EffectTarget>& target,
                                     const plugins::PreviewHandleIndices& indices)
    {
        DynamicsHandles made;
        made.isAvailable = [target] { return target->isInSong(); };

        const auto handleOn = [&target] (int index, bool asGain)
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
        };

        made.threshold = handleOn (indices.threshold, indices.thresholdIsGain);
        made.attack = handleOn (indices.attack, false);
        made.release = handleOn (indices.release, false);
        return made;
    }

    const std::vector<GraphRow>& getGraphTable()
    {
        static const std::vector<GraphRow> table
        {
            { plugins::StereoImagerTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext&)
              { return EffectGraph { std::make_unique<StereoImagerGraph> (ref), StereoImagerGraph::preferredHeight }; } },
            { plugins::EqualiserTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext& context)
              {
                  auto graph = std::make_unique<EqualiserGraph> (ref);
                  if (const auto* row = plugins::findBuiltEffectDescriptor (ref.state["type"].toString());
                      context.preview != nullptr && row != nullptr && row->makePreviewer != nullptr)
                      graph->setSpectrum (std::make_unique<SpectrumPreview> (context.preview, row->makePreviewer()));
                  return EffectGraph { std::move (graph), EqualiserGraph::preferredHeight };
              } },
            { plugins::OvertopTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext& context)
              { return EffectGraph { std::make_unique<OvertopGraph> (ref, context.isActive), OvertopGraph::preferredHeight }; } },

            // The drum kit's compressor, drawn as it is in the kit's own panel.
            { plugins::BusCompressorTarget::xmlTypeName, [] (const plugins::PluginRef& ref, const EffectGraphContext&)
              {
                  auto bus = std::make_shared<plugins::BusCompressorTarget> (ref);
                  auto panel = std::make_unique<CompressorPanel<plugins::BusCompressorTarget>> (
                      *bus, [bus] { return bus->isInSong(); }, true);
                  return EffectGraph { std::move (panel), 150, std::move (bus) };
              } },

            { plugins::DuckerTarget::xmlTypeName, duckerGraph },
        };

        return table;
    }

    // Pictures one above another, each at its own height. One that changes
    // its height (a preview switching views) changes the stack's.
    class StackedGraphs : public juce::Component,
                          private juce::ComponentListener
    {
    public:
        ~StackedGraphs() override
        {
            for (auto& [graph, height] : parts)
                graph->removeComponentListener (this);
        }

        void add (std::unique_ptr<juce::Component> graph, int height)
        {
            addAndMakeVisible (*graph);
            graph->addComponentListener (this);
            parts.push_back ({ std::move (graph), height });
        }

        void resized() override
        {
            // Given less than the pictures want (a window short of room),
            // each gives up its share, so the lower one is not cut off.
            int total = 0;
            for (auto& part : parts)
                total += part.second;
            const auto scale = total > getHeight() && total > 0 ? (float) getHeight() / (float) total : 1.0f;

            const juce::ScopedValueSetter<bool> placing (layingOut, true);
            auto area = getLocalBounds();
            for (size_t i = 0; i < parts.size(); ++i)
            {
                auto& [graph, height] = parts[i];
                graph->setBounds (i + 1 == parts.size() ? area : area.removeFromTop (juce::roundToInt ((float) height * scale)));
            }
        }

    private:
        void componentMovedOrResized (juce::Component& child, bool, bool wasResized) override
        {
            // Only a picture's own change of view, not what resized() gave it.
            if (! wasResized || layingOut)
                return;
            int total = 0;
            bool changed = false;
            for (auto& [graph, height] : parts)
            {
                if (graph.get() == &child && child.getHeight() != height)
                {
                    height = child.getHeight();
                    changed = true;
                }
                total += height;
            }
            if (changed)
                setSize (getWidth(), total);
        }

        std::vector<std::pair<std::unique_ptr<juce::Component>, int>> parts;
        bool layingOut = false;
    };
} // namespace

EffectGraph createEffectGraph (const plugins::PluginRef& ref, EffectGraphContext context)
{
    const auto type = ref.state["type"].toString();

    EffectGraph graph;
    for (const auto& row : getGraphTable())
        if (row.pluginType == type)
            graph = row.make (ref, context);

    // A type that previews gets its picture of what is ahead (a dynamics
    // effect, unless its row drew one already), under the strip that picks
    // the track to show beside it.
    const auto* effect = plugins::findBuiltEffectDescriptor (type);
    if (context.preview == nullptr || effect == nullptr || effect->preview == plugins::EffectPreviewKind::none
        || effect->makePreviewer == nullptr)
        return graph;

    if (effect->preview == plugins::EffectPreviewKind::dynamics)
    {
        // Read from the effect's tree, in its kernel's order.
        auto target = std::make_shared<plugins::EffectTarget> (ref);
        auto values = [target]
        {
            std::vector<float> current (target->getNumParameters());
            for (size_t i = 0; i < current.size(); ++i)
                current[i] = target->getParameter (i).getCurrentValue();
            return current;
        };
        auto dynamics = std::make_unique<DynamicsPreviewGraph> (std::move (values), context.preview, effect->makePreviewer());
        dynamics->setHandles (dynamicsHandles (target, effect->previewHandles));
        auto previewed = std::make_unique<PreviewedGraph> (std::move (dynamics), context.preview, true);
        const auto previewHeight = previewed->getPreferredHeight (DynamicsPreviewGraph::preferredHeight);
        EffectGraph preview { std::move (previewed), previewHeight, target };
        if (! graph)
            return preview;

        // Its row's own picture (the Bus Compressor's panel), with the
        // preview under it.
        auto stack = std::make_unique<StackedGraphs>();
        stack->add (std::move (graph.component), graph.height);
        stack->add (std::move (preview.component), preview.height);
        const auto height = graph.height + preview.height;
        auto owned = std::make_shared<std::pair<std::shared_ptr<void>, std::shared_ptr<void>>> (std::move (graph.owned),
                                                                                                   std::move (preview.owned));
        return { std::move (stack), height, std::move (owned) };
    }

    if (! graph)
        return graph;

    auto previewed = std::make_unique<PreviewedGraph> (std::move (graph.component), context.preview, true);
    graph.height = previewed->getPreferredHeight (graph.height);
    graph.component = std::move (previewed);
    return graph;
}

} // namespace carve::app
