#include "EffectPreviewGraphs.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "Fonts.h"

namespace carve::app
{

namespace
{
    const juce::Colour background { 0xff1c1c20 };
    const juce::Colour grid { 0xff32323a };
    const juce::Colour text { 0xff8a8a94 };
    const juce::Colour inputColour { 0xff4a4a56 };
    const juce::Colour outputColour { 0xffe0a24f };
    const juce::Colour reductionColour { 0xffd8584f };
    const juce::Colour overlayColour { 0xff6fb7c9 };

    // What the level axis covers, and the gain reduction's (from the top).
    constexpr float floorDb = -60.0f;
    constexpr float maxReductionDb = 24.0f;

    // The detector's history: run this long before what is shown, so its
    // envelope has settled where the picture starts.
    constexpr double warmUpSeconds = 2.0;

    // The dynamics graph's legend, in a row of its own under the seconds.
    constexpr float legendHeight = 16.0f;

    // A key's coloured square and its name, left to right along `row`.
    // `line`: drawn as a short line, for what the picture draws as one.
    void drawKey (juce::Graphics& g, juce::Rectangle<float>& row, juce::Colour colour, const juce::String& name, bool line = false)
    {
        g.setColour (colour);
        const auto swatch = row.removeFromLeft (10.0f);
        if (line)
            g.fillRect (swatch.withSizeKeepingCentre (10.0f, 2.0f));
        else
            g.fillRect (swatch.withSizeKeepingCentre (8.0f, 8.0f));
        row.removeFromLeft (3.0f);
        g.setColour (text);
        const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 10.0f;
        g.drawText (name, row.removeFromLeft (width), juce::Justification::centredLeft);
    }

    // A level per this many samples: a few milliseconds at a preview's rate.
    constexpr int stepSamples = 256;

    // The spectra's own scale, apart from the EQ's gain axis.
    constexpr float spectrumTopDb = -6.0f;
    constexpr float spectrumFloorDb = -96.0f;

    float peakDb (std::span<const float> x)
    {
        float peak = 0.0f;
        for (auto s : x)
            peak = std::max (peak, std::abs (s));
        return peak > 1.0e-6f ? 20.0f * std::log10 (peak) : -120.0f;
    }

    // A pixel's worth of bins, averaged as power: the spectrum at `x`.
    float spectrumAt (const std::vector<float>& db, double binHz, float hzLow, float hzHigh)
    {
        if (db.empty() || binHz <= 0.0)
            return spectrumFloorDb;
        const auto last = (int) db.size() - 1;
        auto first = juce::jlimit (1, last, (int) std::floor (hzLow / binHz));
        auto end = juce::jlimit (first, last, (int) std::ceil (hzHigh / binHz));
        double power = 0.0;
        for (int b = first; b <= end; ++b)
            power += std::pow (10.0, db[(size_t) b] / 10.0);
        return (float) (10.0 * std::log10 (std::max (power / (end - first + 1), 1.0e-12)));
    }
} // namespace

//==============================================================================
DynamicsPreviewGraph::DynamicsPreviewGraph (PreviewParameters values, std::shared_ptr<EffectPreviewFeed> s,
                                            std::unique_ptr<plugins::EffectPreviewer> p)
    : parameters (std::move (values)), source (std::move (s)), previewer (std::move (p))
{
    if (source != nullptr)
        source->addChangeListener (this);
    startTimerHz (30);
}

DynamicsPreviewGraph::~DynamicsPreviewGraph()
{
    if (source != nullptr)
        source->removeChangeListener (this);
}

void DynamicsPreviewGraph::timerCallback()
{
    recompute();
}

void DynamicsPreviewGraph::recompute()
{
    playhead = source != nullptr ? source->getPlayheadSeconds() : 0.0;
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    const auto generation = source != nullptr ? source->getGeneration() : 0;
    const auto overlay = source != nullptr ? source->getOverlay() : juce::String();
    auto values = parameters != nullptr ? parameters() : std::vector<float>();
    const auto from = std::max (0.0, playhead - secondsBefore);

    if (signals == nullptr || previewer == nullptr || signals->input.empty())
    {
        if (! shown.inputDb.empty())
        {
            shown = {};
            overlayDb.clear();
            repaint();
        }
        return;
    }

    // Nothing has moved: the picture stands. The window steps a few
    // milliseconds at a time, so playback redraws it smoothly.
    const auto rate = signals->sampleRate;
    const auto steppedFrom = std::floor (from * rate / stepSamples) * stepSamples / rate;
    if (values == shownWith && generation == shownGeneration && juce::exactlyEqual (steppedFrom, shownFrom)
        && overlay == shownOverlay && ! shown.inputDb.empty())
    {
        repaint();
        return;
    }

    // In the render's own samples: it covers a stretch around the playhead,
    // from song sample signals->start.
    const auto start = (std::int64_t) std::llround (steppedFrom * rate) - signals->start;
    const auto end = start + (std::int64_t) ((secondsBefore + secondsAfter) * rate);
    // The overlay is what the detector hears when it is the sidechain's source.
    const auto fedToSidechain = source != nullptr && overlay.isNotEmpty() && overlay == source->getSidechainSource();
    const auto side = fedToSidechain ? std::span<const float> (signals->overlay) : std::span<const float>();

    shown = plugins::previewDynamics (*previewer, values, rate, signals->input, side, start, end,
                                      (std::int64_t) (warmUpSeconds * rate), stepSamples);
    shown.startSeconds += (double) signals->start / rate;
    overlayDb.clear();
    if (! signals->overlay.empty())
        for (auto at = std::max<std::int64_t> (0, start); at < std::min<std::int64_t> (end, (std::int64_t) signals->overlay.size());
             at += stepSamples)
            overlayDb.push_back (peakDb (std::span<const float> (signals->overlay).subspan (
                (size_t) at, (size_t) std::min<std::int64_t> (stepSamples, (std::int64_t) signals->overlay.size() - at))));

    shownWith = std::move (values);
    shownGeneration = generation;
    shownFrom = steppedFrom;
    shownOverlay = overlay;
    repaint();
}

juce::Rectangle<float> DynamicsPreviewGraph::plotArea() const
{
    // Room on the left for the levels, on the right for the last second's
    // label, and under it for the seconds and the legend.
    return getLocalBounds().toFloat().reduced (8.0f, 6.0f).withTrimmedLeft (22.0f).withTrimmedRight (12.0f)
        .withTrimmedBottom (14.0f + legendHeight);
}

float DynamicsPreviewGraph::levelToY (float db) const
{
    const auto area = plotArea();
    return juce::jmap (juce::jlimit (floorDb, 0.0f, db), floorDb, 0.0f, area.getBottom(), area.getY());
}

float DynamicsPreviewGraph::reductionToY (float db) const
{
    const auto area = plotArea();
    return juce::jmap (juce::jlimit (0.0f, maxReductionDb, db), 0.0f, maxReductionDb, area.getY(),
                       area.getY() + area.getHeight() * 0.5f);
}

void DynamicsPreviewGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);
    const auto area = plotArea();
    g.setFont (uiFont (fonts::small));

    for (float db : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f })
    {
        const auto y = levelToY (db);
        g.setColour (grid);
        g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
        g.setColour (text);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (area.getX() - 26.0f, y - 7.0f, 24.0f, 14.0f),
                    juce::Justification::centredRight);
    }

    const auto total = secondsBefore + secondsAfter;
    const auto timeToX = [&] (double seconds)
    { return area.getX() + area.getWidth() * (float) ((seconds - shownFrom) / total); };

    // A line a second, with the seconds ahead of the playhead.
    for (int s = 0; s <= (int) total; ++s)
    {
        const auto t = std::ceil (shownFrom) + s;
        const auto x = timeToX (t);
        if (x < area.getX() || x > area.getRight())
            continue;
        g.setColour (grid);
        g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
        const auto ahead = t - playhead;
        g.setColour (text);
        g.drawText ((ahead >= 0 ? "+" : "") + juce::String (ahead, 0) + "s",
                    juce::Rectangle<float> (x - 20.0f, area.getBottom(), 40.0f, 14.0f), juce::Justification::centred);
    }

    if (shown.inputDb.empty())
    {
        g.setColour (text);
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), area,
                    juce::Justification::centred);
        return;
    }

    const auto stepSeconds = (double) shown.step / shown.sampleRate;
    const auto xOf = [&] (size_t i) { return timeToX (shown.startSeconds + (double) i * stepSeconds); };

    // The input, filled up from the floor.
    juce::Path input;
    input.startNewSubPath (xOf (0), area.getBottom());
    for (size_t i = 0; i < shown.inputDb.size(); ++i)
        input.lineTo (xOf (i), levelToY (shown.inputDb[i]));
    input.lineTo (xOf (shown.inputDb.size() - 1), area.getBottom());
    input.closeSubPath();
    g.setColour (inputColour);
    g.fillPath (input);

    const auto line = [&] (const std::vector<float>& values, auto&& toY, juce::Colour colour, float thickness)
    {
        juce::Path path;
        for (size_t i = 0; i < values.size(); ++i)
        {
            const juce::Point<float> p { xOf (i), toY (values[i]) };
            if (i == 0)
                path.startNewSubPath (p);
            else
                path.lineTo (p);
        }
        g.setColour (colour);
        g.strokePath (path, juce::PathStrokeType (thickness));
    };

    line (overlayDb, [this] (float db) { return levelToY (db); }, overlayColour.withAlpha (0.8f), 1.0f);
    line (shown.outputDb, [this] (float db) { return levelToY (db); }, outputColour, 1.4f);

    // The gain reduction, hanging from the top.
    juce::Path reduction;
    reduction.startNewSubPath (xOf (0), area.getY());
    for (size_t i = 0; i < shown.reductionDb.size(); ++i)
        reduction.lineTo (xOf (i), reductionToY (shown.reductionDb[i]));
    reduction.lineTo (xOf (shown.reductionDb.size() - 1), area.getY());
    reduction.closeSubPath();
    g.setColour (reductionColour.withAlpha (0.45f));
    g.fillPath (reduction);

    // Where the song is now.
    const auto x = timeToX (playhead);
    g.setColour (juce::Colours::white.withAlpha (0.7f));
    g.drawVerticalLine ((int) x, area.getY(), area.getBottom());

    // What each colour is, and the most it pulls ahead of the playhead.
    float most = 0.0f;
    for (size_t i = 0; i < shown.reductionDb.size(); ++i)
        if (shown.startSeconds + (double) i * stepSeconds >= playhead)
            most = std::max (most, shown.reductionDb[i]);
    auto legend = juce::Rectangle<float> (area.getX(), area.getBottom() + 14.0f, area.getWidth(), legendHeight);
    drawKey (g, legend, inputColour.brighter (0.4f), TRANS ("Input"));
    drawKey (g, legend, outputColour, TRANS ("Output"), true);
    drawKey (g, legend, reductionColour, TRANS ("Gain reduction") + " " + juce::String (-most, 1) + " dB");
    if (! overlayDb.empty())
        drawKey (g, legend, overlayColour, TRANS ("Overlay"), true);
}

//==============================================================================
SpectrumPreview::SpectrumPreview (std::shared_ptr<EffectPreviewFeed> s, std::unique_ptr<plugins::EffectPreviewer> p)
    : source (std::move (s)), previewer (std::move (p))
{
}

bool SpectrumPreview::update (std::span<const float> parameters)
{
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    const auto generation = source != nullptr ? source->getGeneration() : 0;
    if (signals == nullptr || signals->input.empty() || previewer == nullptr)
    {
        const auto had = ! input.empty();
        input.clear();
        output.clear();
        overlay.clear();
        return had;
    }

    const auto rate = signals->sampleRate;
    const auto playhead = source->getPlayheadSeconds();
    // From the playhead on, or the render's last seconds when it is past
    // them (the song's, when the render reaches its end); a quarter of a
    // second at a time, so playback does not redo it per frame.
    const auto renderFrom = (double) signals->start / rate;
    const auto renderTo = renderFrom + (double) signals->input.size() / rate;
    const auto from = std::floor (std::clamp (playhead, renderFrom, std::max (renderFrom, renderTo - seconds)) * 4.0) / 4.0;
    const std::vector<float> values (parameters.begin(), parameters.end());

    const auto moved = generation != shownGeneration || ! juce::exactlyEqual (from, shownFrom);
    if (! moved && values == shownWith && ! input.empty())
        return false;

    const auto start = (std::int64_t) std::llround (from * rate) - signals->start;
    const auto end = start + (std::int64_t) (seconds * rate);
    binHz = rate / (2.0 * numBins);
    if (moved)
    {
        input = plugins::averageSpectrumDb (signals->input, start, end, numBins);
        overlay = signals->overlay.empty() ? std::vector<float>()
                                           : plugins::averageSpectrumDb (signals->overlay, start, end, numBins);
    }
    const auto out = plugins::previewOutput (*previewer, values, rate, signals->input, start, end, (std::int64_t) (0.5 * rate));
    output = plugins::averageSpectrumDb (out, 0, (std::int64_t) out.size(), numBins);

    shownWith = values;
    shownGeneration = generation;
    shownFrom = from;
    return true;
}

void SpectrumPreview::paint (juce::Graphics& g, juce::Rectangle<float> area, const std::function<float (float)>& hzToX) const
{
    if (input.empty())
        return;

    const auto toY = [&area] (float db)
    { return juce::jmap (juce::jlimit (spectrumFloorDb, spectrumTopDb, db), spectrumFloorDb, spectrumTopDb, area.getBottom(), area.getY()); };

    // A point a pixel, back from x to the bins it covers.
    std::vector<float> hzOfPixel;
    const auto lowHz = 20.0f, highHz = std::min (20000.0f, (float) (binHz * numBins));
    for (auto x = area.getX(); x <= area.getRight(); x += 1.0f)
        hzOfPixel.push_back (lowHz * std::pow (20000.0f / lowHz, (x - area.getX()) / area.getWidth()));

    const auto pathOf = [&] (const std::vector<float>& db, bool closed)
    {
        juce::Path path;
        for (size_t i = 0; i < hzOfPixel.size(); ++i)
        {
            const auto hz = hzOfPixel[i];
            if (hz > highHz)
                break;
            const auto lo = i > 0 ? std::sqrt (hz * hzOfPixel[i - 1]) : hz;
            const auto hi = i + 1 < hzOfPixel.size() ? std::sqrt (hz * hzOfPixel[i + 1]) : hz;
            const juce::Point<float> p { hzToX (hz), toY (spectrumAt (db, binHz, lo, hi)) };
            if (path.isEmpty())
                path.startNewSubPath (closed ? juce::Point<float> (p.x, area.getBottom()) : p);
            path.lineTo (p);
        }
        if (closed && ! path.isEmpty())
        {
            path.lineTo (path.getCurrentPosition().x, area.getBottom());
            path.closeSubPath();
        }
        return path;
    };

    g.setColour (inputColour.withAlpha (0.8f));
    g.fillPath (pathOf (input, true));
    if (! overlay.empty())
    {
        g.setColour (overlayColour.withAlpha (0.15f));
        g.fillPath (pathOf (overlay, true));
        g.setColour (overlayColour.withAlpha (0.9f));
        g.strokePath (pathOf (overlay, false), juce::PathStrokeType (1.0f));
    }
    g.setColour (juce::Colours::white.withAlpha (0.55f));
    g.strokePath (pathOf (output, false), juce::PathStrokeType (1.0f));

    // What each is, in the top right corner.
    g.setFont (uiFont (fonts::small));
    std::vector<std::tuple<juce::Colour, juce::String, bool>> keys {
        { inputColour.brighter (0.4f), TRANS ("Input"), false },
        { juce::Colours::white.withAlpha (0.7f), TRANS ("Output"), true } };
    if (! overlay.empty())
        keys.emplace_back (overlayColour, TRANS ("Overlay"), true);
    float width = 0.0f;
    for (const auto& [colour, name, line] : keys)
        width += 13.0f + (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 10.0f;
    auto row = area.reduced (4.0f, 2.0f).removeFromTop (14.0f);
    row = row.removeFromRight (std::min (width, row.getWidth()));
    g.setColour (background.withAlpha (0.75f));
    g.fillRect (row.expanded (2.0f, 0.0f));
    for (const auto& [colour, name, line] : keys)
        drawKey (g, row, colour, name, line);
}

void SpectrumPreview::paintFrequencyLabels (juce::Graphics& g, juce::Rectangle<float> area,
                                            const std::function<float (float)>& hzToX)
{
    g.setFont (uiFont (fonts::small));
    g.setColour (text);
    for (float hz : { 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f })
        g.drawText (hz < 1000.0f ? juce::String ((int) hz) : juce::String ((int) (hz / 1000.0f)) + "k",
                    juce::Rectangle<float> (hzToX (hz) - 20.0f, area.getBottom(), 40.0f, 16.0f),
                    juce::Justification::centred);
    g.drawText (TRANS ("Hz"), juce::Rectangle<float> (area.getRight() - 24.0f, area.getBottom(), 24.0f, 16.0f),
                juce::Justification::centredRight);
}

//==============================================================================
PreviewedGraph::PreviewedGraph (std::unique_ptr<juce::Component> g, std::shared_ptr<EffectPreviewFeed> s)
    : graph (std::move (g)), source (std::move (s))
{
    addAndMakeVisible (*graph);

    overlayLabel.setText (TRANS ("Overlay"), juce::dontSendNotification);
    overlayLabel.setFont (uiFont (fonts::small));
    overlayLabel.setColour (juce::Label::textColourId, text);
    addAndMakeVisible (overlayLabel);

    addAndMakeVisible (overlay);
    overlay.onChange = [this]
    {
        const auto index = overlay.getSelectedItemIndex();
        if (source != nullptr && index >= 0 && (size_t) index < overlayIds.size())
            source->setOverlay (overlayIds[(size_t) index]);
    };

    status.setFont (uiFont (fonts::small));
    status.setColour (juce::Label::textColourId, text);
    status.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (status);

    if (source != nullptr)
        source->addChangeListener (this);
    refresh();
}

PreviewedGraph::~PreviewedGraph()
{
    if (source != nullptr)
        source->removeChangeListener (this);
}

void PreviewedGraph::refresh()
{
    overlay.clear (juce::dontSendNotification);
    overlayIds.clear();
    overlayIds.emplace_back();
    overlay.addItem (TRANS ("None"), 1);
    if (source != nullptr)
    {
        for (const auto& [id, name] : source->getTracks())
        {
            overlayIds.push_back (id);
            overlay.addItem (name, (int) overlayIds.size());
        }
        const auto current = std::find (overlayIds.begin(), overlayIds.end(), source->getOverlay());
        overlay.setSelectedItemIndex (current != overlayIds.end() ? (int) (current - overlayIds.begin()) : 0,
                                      juce::dontSendNotification);
        status.setText (source->getStatus(), juce::dontSendNotification);
    }
}

void PreviewedGraph::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (headerHeight).reduced (8, 3);
    overlayLabel.setBounds (header.removeFromLeft (60));
    overlay.setBounds (header.removeFromLeft (180));
    status.setBounds (header);
    graph->setBounds (area);
}

void PreviewedGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);
}

} // namespace carve::app
