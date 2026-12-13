#include "EffectPreviewGraphs.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "AppSettings.h"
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

    // The half bar holding the playhead. It stands while the playhead
    // crosses it, so playback redraws only the playhead's line until the
    // window jumps to the next half bar: nothing scrolls or flickers.
    const auto next = source != nullptr ? plugins::dynamicsWindowAt (*source, playhead) : plugins::BeatWindow {};
    const auto sameWindow = hasWindow && juce::exactlyEqual (next.fromSeconds, window.fromSeconds)
                         && juce::exactlyEqual (next.toSeconds, window.toSeconds);
    hasWindow = source != nullptr;

    if (signals == nullptr || previewer == nullptr || signals->input.empty())
    {
        window = next;
        if (! shown.inputDb.empty())
        {
            shown = {};
            overlayDb.clear();
        }
        repaint();
        return;
    }

    if (values == shownWith && generation == shownGeneration && sameWindow && overlay == shownOverlay
        && ! shown.inputDb.empty())
    {
        repaint();
        return;
    }
    window = next;

    // In the render's own samples: it covers a stretch around the playhead,
    // from song sample signals->start.
    const auto rate = signals->sampleRate;
    const auto step = std::max (1, (int) std::lround (plugins::dynamicsStepSeconds * rate));
    const auto start = (std::int64_t) std::llround (window.fromSeconds * rate) - signals->start;
    const auto end = (std::int64_t) std::llround (window.toSeconds * rate) - signals->start;
    // The overlay is what the detector hears when it is the sidechain's source.
    const auto fedToSidechain = overlay.isNotEmpty() && overlay == source->getSidechainSource();
    const auto side = fedToSidechain ? std::span<const float> (signals->overlay) : std::span<const float>();

    shown = plugins::previewDynamics (*previewer, values, rate, signals->input, side, start, end,
                                      (std::int64_t) (plugins::dynamicsWarmUpSeconds * rate), step);
    shown.startSeconds += (double) signals->start / rate;
    overlayDb.clear();
    if (! signals->overlay.empty())
        for (auto at = std::max<std::int64_t> (0, start); at < std::min<std::int64_t> (end, (std::int64_t) signals->overlay.size());
             at += step)
            overlayDb.push_back (peakDb (std::span<const float> (signals->overlay).subspan (
                (size_t) at, (size_t) std::min<std::int64_t> (step, (std::int64_t) signals->overlay.size() - at))));

    shownWith = std::move (values);
    shownGeneration = generation;
    shownOverlay = overlay;
    repaint();
}

juce::Rectangle<float> DynamicsPreviewGraph::plotArea() const
{
    // Room on the left for the levels, on the right for the last beat's
    // label, and under it for the beats and the legend.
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

float DynamicsPreviewGraph::timeToX (double seconds) const
{
    const auto area = plotArea();
    const auto span = std::max (1.0e-6, window.toSeconds - window.fromSeconds);
    return area.getX() + area.getWidth() * (float) ((seconds - window.fromSeconds) / span);
}

std::optional<float> DynamicsPreviewGraph::peakOver (const std::vector<float>& values, double from, double to) const
{
    if (values.empty() || shown.step <= 0 || shown.sampleRate <= 0.0)
        return std::nullopt;

    const auto stepSeconds = (double) shown.step / shown.sampleRate;
    const auto first = (std::int64_t) std::floor ((from - shown.startSeconds) / stepSeconds);
    // At least the step under `from`, for a pixel narrower than a step.
    const auto end = std::max (first + 1, (std::int64_t) std::ceil ((to - shown.startSeconds) / stepSeconds));
    const auto size = (std::int64_t) values.size();
    if (end <= 0 || first >= size)
        return std::nullopt;

    auto most = values[(size_t) std::max<std::int64_t> (0, first)];
    for (auto i = std::max<std::int64_t> (0, first); i < std::min (end, size); ++i)
        most = std::max (most, values[(size_t) i]);
    return most;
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

    if (hasWindow && source != nullptr)
    {
        // How long a 16th note is here, at the right end of the beats' row:
        // the scale to read an attack or a transient against.
        const auto beats = window.toBeat - window.fromBeat;
        const auto sixteenthMs = beats > 0.0 ? 1000.0 * (window.toSeconds - window.fromSeconds) / (4.0 * beats) : 0.0;
        const auto scaleText = TRANS ("1/16 = <ms> ms").replace ("<ms>", juce::String (juce::roundToInt (sixteenthMs)));
        const auto scaleWidth = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), scaleText) + 4.0f;
        const juce::Rectangle<float> scale (area.getRight() + 12.0f - scaleWidth, area.getBottom(), scaleWidth, 14.0f);
        g.setColour (text);
        g.drawText (scaleText, scale, juce::Justification::centredRight);

        // A line a 16th note, brighter on the beat, and the beats named as
        // the song counts them: bar.beat, from 1.
        for (auto beat = std::ceil (window.fromBeat * 4.0 - 1.0e-6) / 4.0; beat < window.toBeat - 1.0e-6; beat += 0.25)
        {
            if (beat < 0.0)
                continue;
            const auto x = timeToX (source->secondsAt (beat));
            const auto onBeat = std::abs (beat - std::round (beat)) < 1.0e-6;
            g.setColour (onBeat ? grid.brighter (0.25f) : grid);
            g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
            if (! onBeat)
                continue;
            const auto bar = source->barAt (beat);
            const auto name = juce::String (bar.index + 1) + "." + juce::String ((int) std::round (beat - bar.startBeat) + 1);
            const juce::Rectangle<float> label (x - 20.0f, area.getBottom(), 40.0f, 14.0f);
            if (label.getRight() <= scale.getX())
            {
                g.setColour (text);
                g.drawText (name, label, juce::Justification::centred);
            }
        }
    }

    if (shown.inputDb.empty())
    {
        g.setColour (text);
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), area,
                    juce::Justification::centred);
        return;
    }

    // A column a pixel, each the peak of the millisecond steps under it: a
    // transient's first milliseconds stay as sharp as the screen can draw.
    const auto span = window.toSeconds - window.fromSeconds;
    const auto secondsOf = [&] (float x) { return window.fromSeconds + span * (double) ((x - area.getX()) / area.getWidth()); };
    juce::Path output, overlayLine, reduction;
    bool outputStarted = false, overlayStarted = false;
    juce::RectangleList<float> input;
    for (auto x = std::floor (area.getX()); x < area.getRight(); x += 1.0f)
    {
        const auto from = secondsOf (x), to = secondsOf (x + 1.0f);
        const auto mid = x + 0.5f;
        if (const auto db = peakOver (shown.inputDb, from, to))
        {
            const auto y = levelToY (*db);
            input.addWithoutMerging ({ x, y, 1.0f, area.getBottom() - y });
        }
        // A path's first point starts it (Path::isEmpty stays true until a
        // line is added, so it cannot tell).
        const auto addTo = [mid] (juce::Path& path, bool& started, float y)
        {
            if (started)
                path.lineTo (mid, y);
            else
                path.startNewSubPath (mid, y);
            started = true;
        };
        if (const auto db = peakOver (shown.outputDb, from, to))
            addTo (output, outputStarted, levelToY (*db));
        if (const auto db = peakOver (overlayDb, from, to))
            addTo (overlayLine, overlayStarted, levelToY (*db));
        if (const auto db = peakOver (shown.reductionDb, from, to))
        {
            if (reduction.isEmpty())
                reduction.startNewSubPath (mid, area.getY());
            reduction.lineTo (mid, reductionToY (*db));
        }
    }

    // The input, filled up from the floor.
    g.setColour (inputColour);
    g.fillRectList (input);

    g.setColour (overlayColour.withAlpha (0.8f));
    g.strokePath (overlayLine, juce::PathStrokeType (1.0f));
    g.setColour (outputColour);
    g.strokePath (output, juce::PathStrokeType (1.4f));

    // The gain reduction, hanging from the top.
    if (! reduction.isEmpty())
    {
        reduction.lineTo (reduction.getCurrentPosition().x, area.getY());
        reduction.closeSubPath();
        g.setColour (reductionColour.withAlpha (0.45f));
        g.fillPath (reduction);
    }

    // Where the song is now.
    const auto x = timeToX (playhead);
    if (x >= area.getX() && x <= area.getRight())
    {
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
    }

    // What each colour is, and the most it pulls in the window.
    float most = 0.0f;
    for (auto r : shown.reductionDb)
        most = std::max (most, r);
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

void SpectrumPreview::setMode (Mode m)
{
    if (m == mode)
        return;
    mode = m;
    clear();
}

void SpectrumPreview::clear()
{
    input.clear();
    output.clear();
    overlay.clear();
    before = {};
    after = {};
    shownWith.clear();
    shownGeneration = -1;
    shownFrom = -1.0;
    beforeStale = afterStale = true;
}

bool SpectrumPreview::update (std::span<const float> parameters)
{
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    if (signals == nullptr || signals->input.empty() || previewer == nullptr)
    {
        const auto had = ! input.empty() || before.frames > 0;
        clear();
        return had;
    }

    const std::vector<float> values (parameters.begin(), parameters.end());
    return mode == Mode::spectrum ? updateSpectrum (*signals, values) : updateSpectrogram (*signals, values);
}

bool SpectrumPreview::updateSpectrum (const plugins::PreviewSignals& signals, const std::vector<float>& values)
{
    const auto generation = source->getGeneration();
    const auto rate = signals.sampleRate;
    // Around the playhead, or the render's ends when it is past them (the
    // song's, when the render reaches its end); moved a frame of the
    // screen's at a time, so playback redoes it as often as it is drawn.
    const auto renderFrom = (double) signals.start / rate;
    const auto renderTo = renderFrom + (double) signals.input.size() / rate;
    const auto centre = std::clamp (source->getPlayheadSeconds(), renderFrom + spectrumSeconds,
                                    std::max (renderFrom + spectrumSeconds, renderTo - spectrumSeconds));
    const auto from = std::round ((centre - spectrumSeconds) * 60.0) / 60.0;

    const auto moved = generation != shownGeneration || ! juce::exactlyEqual (from, shownFrom);
    if (! moved && values == shownWith && ! input.empty())
        return false;

    const auto start = (std::int64_t) std::llround (from * rate) - signals.start;
    const auto end = start + (std::int64_t) (2.0 * spectrumSeconds * rate);
    binHz = rate / (2.0 * numBins);
    if (moved || input.empty())
    {
        input = plugins::averageSpectrumDb (signals.input, start, end, numBins);
        overlay = signals.overlay.empty() ? std::vector<float>()
                                          : plugins::averageSpectrumDb (signals.overlay, start, end, numBins);
    }
    // The EQ over the same stretch, from the stored input: turning a knob
    // runs only this, never the render.
    const auto out = plugins::previewOutput (*previewer, values, rate, signals.input, start, end,
                                             (std::int64_t) (warmUpSeconds * rate));
    output = plugins::averageSpectrumDb (out, 0, (std::int64_t) out.size(), numBins);

    shownWith = values;
    shownGeneration = generation;
    shownFrom = from;
    return true;
}

bool SpectrumPreview::updateSpectrogram (const plugins::PreviewSignals& signals, const std::vector<float>& values)
{
    const auto generation = source->getGeneration();
    const auto rate = signals.sampleRate;
    playhead = source->getPlayheadSeconds();

    // The bar holding the playhead: it stands while the playhead crosses
    // it (only the playhead's line moves) and jumps a bar at a time.
    const auto next = plugins::beatWindowAt (*source, playhead, 1);
    const auto moved = generation != shownGeneration || ! juce::exactlyEqual (next.fromSeconds, window.fromSeconds)
                    || ! juce::exactlyEqual (next.toSeconds, window.toSeconds) || before.frames == 0;
    if (! moved && values == shownWith)
        return true;   // the playhead's line moved

    window = next;
    binHz = rate / (2.0 * numBins);
    const auto from = (std::int64_t) std::llround (window.fromSeconds * rate) - signals.start;
    const auto to = (std::int64_t) std::llround (window.toSeconds * rate) - signals.start;
    if (moved)
    {
        before = plugins::spectrogram (signals.input, from, to, spectrogramFrames, spectrogramWindow, numBins);
        beforeStale = true;
    }

    // The EQ's output over the bar and the half frame either side its
    // frames reach into, run from the stored input with its warm-up.
    const auto margin = (std::int64_t) spectrogramWindow / 2;
    const auto outFrom = std::max<std::int64_t> (0, from - margin);
    const auto out = plugins::previewOutput (*previewer, values, rate, signals.input, outFrom, to + margin,
                                             (std::int64_t) (warmUpSeconds * rate));
    after = plugins::spectrogram (out, from - outFrom, to - outFrom, spectrogramFrames, spectrogramWindow, numBins);

    shownWith = values;
    shownGeneration = generation;
    afterStale = true;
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


namespace
{
    // The spectrogram's colours, quiet to loud: from the background through
    // violet and red to a pale yellow, so the eye reads brightness as level
    // and the steps between are smooth.
    juce::Colour spectrogramColour (float proportion)
    {
        static const auto table = []
        {
            juce::ColourGradient gradient (juce::Colour (0xff1c1c20), 0.0f, 0.0f, juce::Colour (0xfffff2c0), 1.0f, 0.0f, false);
            gradient.addColour (0.25, juce::Colour (0xff3a2470));
            gradient.addColour (0.5, juce::Colour (0xffa0306e));
            gradient.addColour (0.75, juce::Colour (0xffeb7a32));
            std::array<juce::Colour, 256> colours;
            for (size_t i = 0; i < colours.size(); ++i)
                colours[i] = gradient.getColourAtPosition ((double) i / 255.0);
            return colours;
        }();
        return table[(size_t) juce::jlimit (0, 255, (int) std::lround (proportion * 255.0f))];
    }

    // The levels the spectrogram's colours span.
    constexpr float spectrogramFloorDb = -84.0f, spectrogramTopDb = -12.0f;

    // A spectrogram as an image a column per pixel column of the axis it is
    // drawn on (frequency through `hzOf`) and a row per frame: a column a
    // bin's width or more averages its bins' power; a narrower one, in the
    // low end, reads between the two bins about it, so the low end is
    // smooth rather than blocks.
    juce::Image spectrogramImage (const plugins::Spectrogram& s, double binHz, int width,
                                  const std::function<float (float)>& hzOf)
    {
        juce::Image image (juce::Image::RGB, std::max (1, width), std::max (1, s.frames), false);
        if (s.frames == 0 || s.numBins == 0 || binHz <= 0.0)
            return image;

        const auto nyquist = binHz * s.numBins;
        juce::Image::BitmapData pixels (image, juce::Image::BitmapData::writeOnly);
        for (int x = 0; x < width; ++x)
        {
            const auto lo = (double) hzOf ((float) x), hi = (double) hzOf ((float) x + 1.0f);
            const auto first = lo / binHz, last = hi / binHz;
            for (int f = 0; f < s.frames; ++f)
            {
                const auto* row = s.power.data() + (size_t) f * (size_t) s.numBins;
                double power = 0.0;
                if (hi >= nyquist)
                    power = 0.0;
                else if (last - first < 1.0)
                {
                    const auto at = std::clamp (0.5 * (first + last), 0.0, (double) s.numBins - 1.001);
                    const auto b = (int) at;
                    power = row[b] + (row[b + 1] - row[b]) * (at - b);
                }
                else
                {
                    const auto b0 = (int) std::ceil (first), b1 = std::min (s.numBins - 1, (int) std::floor (last));
                    for (int b = b0; b <= b1; ++b)
                        power += row[b];
                    power /= std::max (1, b1 - b0 + 1);
                }
                const auto db = power > 1.0e-12 ? 10.0f * (float) std::log10 (power) : -120.0f;
                pixels.setPixelColour (x, f, spectrogramColour ((db - spectrogramFloorDb) / (spectrogramTopDb - spectrogramFloorDb)));
            }
        }
        return image;
    }
} // namespace

void SpectrumPreview::paintSpectrogram (juce::Graphics& g, juce::Rectangle<float> area,
                                        const std::function<float (float)>& hzToX) const
{
    area = area.withTrimmedTop (6.0f);
    auto top = area.removeFromTop ((float) spectrogramPanelHeight);
    area.removeFromTop (4.0f);
    auto bottom = area.removeFromTop ((float) spectrogramPanelHeight);
    g.setColour (background);
    g.fillRect (top);
    g.fillRect (bottom);
    if (before.frames == 0 || source == nullptr)
    {
        g.setColour (text);
        g.setFont (uiFont (fonts::small));
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), top.getUnion (bottom),
                    juce::Justification::centred);
        return;
    }

    // The axis back from pixels to hertz, by inverting hzToX's log scale
    // from two of its points.
    const auto x20 = hzToX (20.0f), x20k = hzToX (20000.0f);
    const auto hzOf = [&] (float column)
    { return 20.0f * std::pow (1000.0f, (top.getX() + column - x20) / std::max (1.0f, x20k - x20)); };
    const auto width = (int) std::ceil (top.getWidth());
    // A knob turned redraws only the after's.
    if (beforeStale || width != imagesWidth)
        beforeImage = spectrogramImage (before, binHz, width, hzOf);
    if (afterStale || width != imagesWidth)
        afterImage = spectrogramImage (after, binHz, width, hzOf);
    beforeStale = afterStale = false;
    imagesWidth = width;

    g.setFont (uiFont (fonts::small));
    const auto span = std::max (1.0e-6, window.toSeconds - window.fromSeconds);
    for (const auto& [panel, image, name] : { std::tuple { top, &beforeImage, TRANS ("Input") },
                                              std::tuple { bottom, &afterImage, TRANS ("Output") } })
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (*image, panel, juce::RectanglePlacement::stretchToFit);

        // The beats across it, down being later, named bar.beat at the right.
        const auto yOf = [&] (double seconds)
        { return panel.getY() + panel.getHeight() * (float) ((seconds - window.fromSeconds) / span); };
        for (auto beat = std::ceil (window.fromBeat - 1.0e-6); beat < window.toBeat - 1.0e-6; beat += 1.0)
        {
            if (beat < 0.0)
                continue;
            const auto y = yOf (source->secondsAt (beat));
            const auto bar = source->barAt (beat);
            const auto downbeat = std::abs (beat - bar.startBeat) < 1.0e-6;
            g.setColour (juce::Colours::white.withAlpha (downbeat ? 0.3f : 0.12f));
            g.drawHorizontalLine ((int) y, panel.getX(), panel.getRight());
            g.setColour (text);
            g.drawText (juce::String (bar.index + 1) + "." + juce::String ((int) std::round (beat - bar.startBeat) + 1),
                        juce::Rectangle<float> (panel.getRight() - 34.0f, y, 32.0f, 12.0f), juce::Justification::centredRight);
        }

        // Where the song is now.
        if (const auto y = yOf (playhead); y >= panel.getY() && y <= panel.getBottom())
        {
            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.drawHorizontalLine ((int) y, panel.getX(), panel.getRight());
        }

        // What it is, in its top left corner.
        const auto label = juce::Rectangle<float> (panel.getX() + 2.0f, panel.getY() + 2.0f,
                                                   (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 8.0f, 13.0f);
        g.setColour (background.withAlpha (0.75f));
        g.fillRect (label);
        g.setColour (text.brighter (0.4f));
        g.drawText (name, label, juce::Justification::centred);
    }
}

//==============================================================================
PreviewedGraph::PreviewedGraph (std::unique_ptr<juce::Component> g, std::shared_ptr<EffectPreviewFeed> s,
                                bool rememberMode)
    : graph (std::move (g)), source (std::move (s))
{
    addAndMakeVisible (*graph);

    // A switch between the picture's views, the one kept in the settings
    // chosen to begin with.
    modes = dynamic_cast<PreviewModes*> (graph.get());
    if (modes != nullptr)
    {
        if (rememberMode)
            modeSetting = modes->getPreviewModeSetting();
        const auto all = modes->getPreviewModes();
        auto chosen = modes->getPreviewMode();
        if (modeSetting.isNotEmpty())
        {
            const auto kept = AppSettings::get().getValue (modeSetting);
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].id == kept)
                    chosen = (int) i;
        }
        for (size_t i = 0; i < all.size(); ++i)
        {
            auto* button = modeButtons.add (std::make_unique<juce::TextButton> (all[i].name));
            button->setRadioGroupId (1);
            button->setClickingTogglesState (true);
            button->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                                       | (i + 1 < all.size() ? juce::Button::ConnectedOnRight : 0));
            button->onClick = [this, i] { if (modeButtons[(int) i]->getToggleState()) choose ((int) i); };
            addAndMakeVisible (button);
        }
        if (chosen != modes->getPreviewMode())
            modes->setPreviewMode (chosen);
        if (auto* button = modeButtons[chosen])
            button->setToggleState (true, juce::dontSendNotification);
    }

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

int PreviewedGraph::getPreferredHeight (int graphHeight) const
{
    if (modes != nullptr)
    {
        const auto all = modes->getPreviewModes();
        const auto mode = modes->getPreviewMode();
        if (mode >= 0 && (size_t) mode < all.size())
            graphHeight = all[(size_t) mode].height;
    }
    return headerHeight + graphHeight;
}

void PreviewedGraph::choose (int mode)
{
    if (modes == nullptr || mode == modes->getPreviewMode())
        return;

    modes->setPreviewMode (mode);
    const auto all = modes->getPreviewModes();
    if (modeSetting.isNotEmpty() && mode >= 0 && (size_t) mode < all.size())
        AppSettings::get().setValue (modeSetting, all[(size_t) mode].id);

    // Taller or shorter: the window holding it follows.
    setSize (getWidth(), getPreferredHeight (graph->getHeight()));
    resized();
}

void PreviewedGraph::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (headerHeight).reduced (8, 3);
    if (! modeButtons.isEmpty())
    {
        // The switch at the right, each button as wide as its name.
        for (int i = modeButtons.size(); --i >= 0;)
        {
            auto* button = modeButtons[i];
            button->setBounds (header.removeFromRight (
                juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::small), button->getButtonText()) + 20));
        }
        header.removeFromRight (6);
    }
    overlayLabel.setBounds (header.removeFromLeft (60));
    overlay.setBounds (header.removeFromLeft (std::min (180, header.getWidth())));
    status.setBounds (header);
    graph->setBounds (area);
}

void PreviewedGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);
}

} // namespace carve::app
