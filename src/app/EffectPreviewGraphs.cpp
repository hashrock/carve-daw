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

    // The gain reduction the top half of the plot covers with all of the
    // level axis (LevelRange) shown; zoomed in, less, in step with it.
    constexpr float maxReductionDb = 24.0f;
    // A press of a zoom button, and the buttons' size.
    constexpr float zoomStep = 1.5f;
    constexpr int zoomButtonWidth = isTouchUi ? 40 : 24, zoomButtonHeight = isTouchUi ? 32 : 20;

    // The dynamics graph's legend, in a row of its own under the seconds.
    constexpr float legendHeight = 16.0f;

    // The graph view's handles (DynamicsPreviewGraph::setHandles): the
    // threshold's line, the attack's and release's spans and the round
    // handles at their ends. What can be grabbed is a finger's width on a
    // touch screen, as the EQ's handles are not: they sit apart, these on a
    // busy plot.
    const juce::Colour thresholdColour { 0xffd8d8dc };
    const juce::Colour attackColour { 0xff9ccc65 };
    const juce::Colour releaseColour { 0xffb39ddb };
    constexpr float handleRadius = 8.5f;
    constexpr float handleGrabRadius = isTouchUi ? 24.0f : 13.0f;
    constexpr float lineGrabDistance = isTouchUi ? 16.0f : 6.0f;
    constexpr float timeRowY = 14.0f, timeRowGap = 24.0f;
    constexpr float timeDragPixelsPerDoubling = isTouchUi ? 60.0f : 40.0f;
    // Less gain reduction swinging in than this in the window, and the
    // times have nothing in the picture to be measured from.
    constexpr float minimumSwingDb = 0.5f;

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
    // The detail view's levels: a mean square over this long around each
    // step. A millisecond's peak wobbles with the waveform; this follows the
    // envelope, and after and before wobble alike, so their difference is
    // what the effect did.
    constexpr double detailSmoothingSeconds = 0.010;
    // What the detail view's difference covers, from +12 down.
    constexpr float differenceTopDb = 12.0f, differenceSpanDb = 36.0f;
    // Below this, a level is silence, and the difference there means nothing.
    constexpr float detailQuietDb = -70.0f;
    // Knob moves this far apart are separate moves: the detail view
    // compares with the settings before the latest.
    constexpr std::uint32_t knobMoveGapMs = 700;
    // The detail view's zoom: from this to all that is worked out.
    constexpr double detailMinSpan = 0.02;
    // A render's first second, before the instruments have settled
    // (EffectPreviewSource), which the detail view leaves out.
    constexpr double renderSettleSeconds = 1.0;

    // Mean squares per step, smoothed over `width` steps, in dB.
    std::vector<float> smoothedDb (const std::vector<float>& power, int width)
    {
        std::vector<float> out (power.size());
        const auto half = std::max (0, width / 2);
        double sum = 0.0;
        int count = 0;
        // A running sum over [i - half, i + half].
        for (int i = 0; i < std::min ((int) power.size(), half); ++i, ++count)
            sum += power[(size_t) i];
        for (int i = 0; i < (int) power.size(); ++i)
        {
            if (const auto in = i + half; in < (int) power.size())
            {
                sum += power[(size_t) in];
                ++count;
            }
            if (const auto outIndex = i - half - 1; outIndex >= 0)
            {
                sum -= power[(size_t) outIndex];
                --count;
            }
            const auto mean = std::max (0.0, sum / std::max (1, count));
            out[(size_t) i] = mean > 1.0e-12 ? (float) (10.0 * std::log10 (mean)) : -120.0f;
        }
        return out;
    }

    // The song's beats across [from, to) of `plot`: a line a 16th note when
    // they are far enough apart, brighter on the beat, the beats named
    // bar.beat (from 1) in the 14 pixels under `labels` while they fit, and
    // the 16th's length at the right of that row.
    void paintBeats (juce::Graphics& g, const EffectPreviewFeed& beatGrid, juce::Rectangle<float> plot,
                     juce::Rectangle<float> labels, double from, double to, double fromBeat, double toBeat,
                     const std::function<float (double)>& timeToX)
    {
        const auto beats = toBeat - fromBeat;
        if (beats <= 0.0 || to <= from)
            return;
        const auto sixteenthMs = 1000.0 * (to - from) / (4.0 * beats);
        const auto scaleText = TRANS ("1/16 = <ms> ms").replace ("<ms>", juce::String (juce::roundToInt (sixteenthMs)));
        const auto scaleWidth = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), scaleText) + 4.0f;
        const juce::Rectangle<float> scale (labels.getRight() + 12.0f - scaleWidth, labels.getBottom(), scaleWidth, 14.0f);
        g.setColour (text);
        g.drawText (scaleText, scale, juce::Justification::centredRight);

        const auto pixelsPerBeat = plot.getWidth() / (float) beats;
        const auto step = pixelsPerBeat >= 24.0f ? 0.25 : pixelsPerBeat >= 6.0f ? 1.0 : 4.0;
        auto lastLabel = -1.0e9f;
        for (auto beat = std::ceil (fromBeat / step - 1.0e-6) * step; beat < toBeat - 1.0e-6; beat += step)
        {
            if (beat < 0.0)
                continue;
            const auto x = timeToX (beatGrid.secondsAt (beat));
            const auto onBeat = std::abs (beat - std::round (beat)) < 1.0e-6;
            g.setColour (onBeat ? grid.brighter (0.25f) : grid);
            g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
            if (! onBeat || x - lastLabel < 36.0f)
                continue;
            const auto bar = beatGrid.barAt (beat);
            const auto name = juce::String (bar.index + 1) + "." + juce::String ((int) std::round (beat - bar.startBeat) + 1);
            const juce::Rectangle<float> label (x - 20.0f, labels.getBottom(), 40.0f, 14.0f);
            if (label.getRight() <= scale.getX())
            {
                g.setColour (text);
                g.drawText (name, label, juce::Justification::centred);
                lastLabel = x;
            }
        }
    }
} // namespace

//==============================================================================
DynamicsPreviewGraph::DynamicsPreviewGraph (PreviewParameters values, std::shared_ptr<EffectPreviewFeed> s,
                                            std::unique_ptr<plugins::EffectPreviewer> p)
    : parameters (std::move (values)), source (std::move (s)), previewer (std::move (p))
{
    pinButton.setButtonText (TRANS ("Pin"));
    pinButton.setClickingTogglesState (true);
    pinButton.setTooltip (TRANS ("Hold these settings to compare the next moves with"));
    pinButton.onClick = [this] { pin (pinButton.getToggleState()); };
    addChildComponent (pinButton);

    zoomOutButton.setButtonText (juce::String::charToString (0x2212));
    zoomOutButton.setTooltip (TRANS ("Show more of the levels"));
    zoomOutButton.onClick = [this] { zoomLevels (zoomStep); };
    zoomOutButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    zoomInButton.setButtonText ("+");
    zoomInButton.setTooltip (TRANS ("Zoom in on the levels"));
    zoomInButton.onClick = [this] { zoomLevels (1.0f / zoomStep); };
    zoomInButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    addAndMakeVisible (zoomOutButton);
    addAndMakeVisible (zoomInButton);
    updateZoomButtons();

    if (source != nullptr)
        source->addChangeListener (this);
    startTimerHz (30);
}

DynamicsPreviewGraph::~DynamicsPreviewGraph()
{
    if (source != nullptr)
        source->removeChangeListener (this);
}

std::vector<PreviewModes::Mode> DynamicsPreviewGraph::getPreviewModes() const
{
    return { { "graph", TRANS ("Graph"), preferredHeight }, { "detail", TRANS ("Detail"), detailHeight } };
}

void DynamicsPreviewGraph::setPreviewMode (int mode)
{
    detailed = mode == 1;
    pinButton.setVisible (detailed);
    // Worked out again for the view now shown.
    shown = {};
    detail = {};
    resized();
    recompute();
}

void DynamicsPreviewGraph::pin (bool on)
{
    pinned = on;
    if (on)
    {
        compareTo = parameters != nullptr ? parameters() : std::vector<float>();
        lastValues = compareTo;
    }
    pinButton.setToggleState (on, juce::dontSendNotification);
    recompute();
}

void DynamicsPreviewGraph::showDetail (double fromSeconds, double toSeconds)
{
    viewHeld = true;
    viewFrom = fromSeconds;
    viewTo = std::max (fromSeconds + detailMinSpan, toSeconds);
    repaint();
}

void DynamicsPreviewGraph::timerCallback()
{
    recompute();
}

void DynamicsPreviewGraph::noteKnobs (const std::vector<float>& values)
{
    if (values == lastValues)
        return;

    // A move after a pause is a new one: what to compare with is where the
    // knobs were before it, unless the Pin button holds that.
    const auto now = juce::Time::getMillisecondCounter();
    if (! pinned && ! lastValues.empty() && now - lastMoveMs > knobMoveGapMs)
        compareTo = lastValues;
    lastValues = values;
    lastMoveMs = now;
}

void DynamicsPreviewGraph::recompute()
{
    playhead = source != nullptr ? source->getPlayheadSeconds() : 0.0;
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    const auto generation = source != nullptr ? source->getGeneration() : 0;
    const auto overlay = source != nullptr ? source->getOverlay() : juce::String();
    auto values = parameters != nullptr ? parameters() : std::vector<float>();
    noteKnobs (values);

    // The half bar holding the playhead. It stands while the playhead
    // crosses it, so playback redraws only the playhead's line until the
    // window jumps to the next half bar: nothing scrolls or flickers.
    const auto next = source != nullptr ? plugins::dynamicsWindowAt (*source, playhead) : plugins::BeatWindow {};
    const auto sameWindow = hasWindow && juce::exactlyEqual (next.fromSeconds, window.fromSeconds)
                         && juce::exactlyEqual (next.toSeconds, window.toSeconds);
    hasWindow = source != nullptr;
    if (! viewHeld)
    {
        viewFrom = next.fromSeconds;
        viewTo = next.toSeconds;
    }

    if (signals == nullptr || previewer == nullptr || signals->input.empty())
    {
        window = next;
        shown = {};
        overlayDb.clear();
        detail = {};
        repaint();
        return;
    }

    if (detailed)
    {
        window = next;
        recomputeDetail (signals, generation, overlay, values);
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

void DynamicsPreviewGraph::recomputeDetail (const std::shared_ptr<const plugins::PreviewSignals>& signals, int generation,
                                            const juce::String& overlay, const std::vector<float>& values)
{
    const auto heard = generation != detailGeneration || overlay != detailOverlay || detail.input.empty();
    const auto turned = values != detailWith;
    const auto compared = compareTo != comparedWith;
    if (! heard && ! turned && ! compared)
        return;

    // All that is rendered, past the instruments' settling and the
    // detector's warm-up (none at the song's start, where nothing came
    // before): a few seconds either side of the playhead to zoom out over.
    const auto rate = signals->sampleRate;
    const auto step = std::max (1, (int) std::lround (plugins::dynamicsStepSeconds * rate));
    const auto length = (std::int64_t) signals->input.size();
    const auto warmUp = (std::int64_t) (plugins::dynamicsWarmUpSeconds * rate);
    const auto from = signals->start > 0 ? std::min (length, (std::int64_t) (renderSettleSeconds * rate) + warmUp) : 0;
    const auto fedToSidechain = overlay.isNotEmpty() && overlay == source->getSidechainSource();
    const auto side = fedToSidechain ? std::span<const float> (signals->overlay) : std::span<const float>();
    const auto width = std::max (1, (int) std::lround (detailSmoothingSeconds / plugins::dynamicsStepSeconds));

    if (heard || turned)
    {
        const auto now = plugins::previewDynamics (*previewer, values, rate, signals->input, side, from, length, warmUp, step);
        detail.startSeconds = now.startSeconds + (double) signals->start / rate;
        detail.stepSeconds = (double) step / rate;
        detail.input = smoothedDb (now.inputPower, width);
        detail.output = smoothedDb (now.outputPower, width);
    }

    if (heard || compared)
    {
        detail.compared.clear();
        if (! compareTo.empty() && compareTo.size() == values.size())
            detail.compared = smoothedDb (plugins::previewDynamics (*previewer, compareTo, rate, signals->input, side, from,
                                                                    length, warmUp, step).outputPower, width);
    }

    if (heard)
    {
        std::vector<float> power;
        if (! signals->overlay.empty())
            for (auto at = from; at + step <= std::min (length, (std::int64_t) signals->overlay.size()); at += step)
            {
                double sum = 0.0;
                for (auto i = at; i < at + step; ++i)
                    sum += (double) signals->overlay[(size_t) i] * signals->overlay[(size_t) i];
                power.push_back ((float) (sum / step));
            }
        detail.overlay = smoothedDb (power, width);
    }

    detailWith = values;
    comparedWith = compareTo;
    detailGeneration = generation;
    detailOverlay = overlay;
}

juce::Rectangle<float> DynamicsPreviewGraph::plotArea() const
{
    // Room on the left for the levels, on the right for the last beat's
    // label, and under it for the beats and the legend.
    return getLocalBounds().toFloat().reduced (8.0f, 6.0f).withTrimmedLeft (22.0f).withTrimmedRight (12.0f)
        .withTrimmedBottom (14.0f + legendHeight);
}

void DynamicsPreviewGraph::resized()
{
    const auto area = plotArea();
    pinButton.setBounds (juce::Rectangle<float> (area.getRight() + 12.0f - 64.0f, area.getBottom() + 14.0f, 64.0f, legendHeight)
                             .toNearestInt());

    // In the levels' bottom right corner; the bottom left is where a held
    // handle is spelled out.
    auto zoom = levelsArea().toNearestInt().reduced (4).removeFromBottom (zoomButtonHeight);
    zoomInButton.setBounds (zoom.removeFromRight (zoomButtonWidth));
    zoomOutButton.setBounds (zoom.removeFromRight (zoomButtonWidth));
}

juce::Rectangle<float> DynamicsPreviewGraph::levelsArea() const
{
    auto area = plotArea();
    return detailed ? area.removeFromTop (std::round (area.getHeight() * 0.6f)) : area;
}

float DynamicsPreviewGraph::levelToY (float db) const
{
    const auto area = levelsArea();
    // A level over the axis' top runs along it rather than out of sight.
    return juce::jmap (std::min (LevelRange::topDb, db), levels.low, levels.high, area.getBottom(), area.getY());
}

float DynamicsPreviewGraph::yToLevel (float y) const
{
    const auto area = levelsArea();
    return juce::jmap (y, area.getBottom(), area.getY(), levels.low, levels.high);
}

float DynamicsPreviewGraph::reductionToY (float db) const
{
    const auto area = plotArea();
    const auto shownDb = maxReductionDb * levels.span() / LevelRange::fullSpanDb;
    return area.getY() + area.getHeight() * 0.5f * std::max (0.0f, db) / shownDb;
}

void DynamicsPreviewGraph::paintLevelGrid (juce::Graphics& g) const
{
    const auto area = levelsArea();
    const auto step = levels.gridStep();
    // Every other label where the window has cut the picture short and
    // they would run into each other.
    const auto crowded = area.getHeight() * step / levels.span() < 15.0f;
    for (auto line = (int) std::floor (levels.high / step); (float) line * step > levels.low + 0.01f; --line)
    {
        const auto db = (float) line * step;
        const auto y = levelToY (db);
        g.setColour (grid);
        g.drawHorizontalLine ((int) y, area.getX(), area.getRight());
        if (crowded && line % 2 != 0)
            continue;
        g.setColour (text);
        g.drawText (juce::String (juce::roundToInt (db)), juce::Rectangle<float> (area.getX() - 26.0f, y - 7.0f, 24.0f, 14.0f),
                    juce::Justification::centredRight);
    }
}

void DynamicsPreviewGraph::zoomLevelsAround (float db, float factor)
{
    levels.zoomAround (db, factor);
    updateZoomButtons();
    repaint();
}

void DynamicsPreviewGraph::zoomLevels (float factor)
{
    const auto available = handles.isAvailable == nullptr || handles.isAvailable();
    const auto threshold = available && handles.threshold ? handles.threshold.value() : LevelRange::topDb;
    zoomLevelsAround (levels.contains (threshold) ? threshold : levels.high, factor);
}

void DynamicsPreviewGraph::updateZoomButtons()
{
    zoomOutButton.setEnabled (! levels.isFull());
    zoomInButton.setEnabled (! levels.isClosest());
}

float DynamicsPreviewGraph::timeToX (double seconds) const
{
    const auto area = plotArea();
    const auto from = detailed ? viewFrom : window.fromSeconds;
    const auto to = detailed ? viewTo : window.toSeconds;
    const auto span = std::max (1.0e-6, to - from);
    return area.getX() + area.getWidth() * (float) ((seconds - from) / span);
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
    if (detailed)
    {
        paintDetail (g);
        return;
    }

    g.fillAll (background);
    const auto area = plotArea();
    g.setFont (uiFont (fonts::small));

    paintLevelGrid (g);

    if (hasWindow && source != nullptr)
        paintBeats (g, *source, area, area, window.fromSeconds, window.toSeconds, window.fromBeat, window.toBeat,
                    [this] (double seconds) { return timeToX (seconds); });

    if (shown.inputDb.empty())
    {
        g.setColour (text);
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), area,
                    juce::Justification::centred);
        // The settings can still be set with nothing to show them against.
        paintHandles (g);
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
            const auto y = juce::jlimit (area.getY(), area.getBottom(), levelToY (*db));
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

    // Zoomed in, the lines run out of the plot.
    g.saveState();
    g.reduceClipRegion (area.getSmallestIntegerContainer());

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
    g.restoreState();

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

    paintHandles (g);
}

void DynamicsPreviewGraph::paintDetail (juce::Graphics& g)
{
    g.fillAll (background);
    g.setFont (uiFont (fonts::small));

    // The levels over the difference, the beats and the legend under both.
    const auto area = plotArea();
    auto plots = area;
    const auto levelPlot = levelsArea();
    plots.removeFromTop (levelPlot.getHeight());
    plots.removeFromTop (14.0f);   // the difference's title
    const auto difference = plots;
    const auto differenceY = [difference] (float db)
    {
        return juce::jmap (juce::jlimit (differenceTopDb - differenceSpanDb, differenceTopDb, db),
                           differenceTopDb - differenceSpanDb, differenceTopDb, difference.getBottom(), difference.getY());
    };

    paintLevelGrid (g);
    for (float db : { 12.0f, 0.0f, -12.0f })
    {
        g.setColour (juce::exactlyEqual (db, 0.0f) ? grid.brighter (0.4f) : grid);
        g.drawHorizontalLine ((int) differenceY (db), difference.getX(), difference.getRight());
        g.setColour (text);
        g.drawText ((db > 0.0f ? "+" : "") + juce::String ((int) db),
                    juce::Rectangle<float> (difference.getX() - 26.0f, differenceY (db) - 7.0f, 24.0f, 14.0f),
                    juce::Justification::centredRight);
    }
    // How to zoom, where it fits beside the title.
    const auto title = TRANS ("Output minus input (dB)");
    g.setColour (text);
    g.drawText (title, difference.withY (levelPlot.getBottom()).withHeight (14.0f),
                juce::Justification::centredLeft);
    const auto hint = TRANS ("wheel: zoom, drag: scroll, double-click: reset");
    if (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), title + "    " + hint) < (int) difference.getWidth())
        g.drawText (hint, difference.withY (levelPlot.getBottom()).withHeight (14.0f), juce::Justification::centredRight);

    if (source != nullptr)
        paintBeats (g, *source, area, area, viewFrom, viewTo, source->beatAt (viewFrom), source->beatAt (viewTo),
                    [this] (double seconds) { return timeToX (seconds); });

    if (detail.input.empty())
    {
        g.setColour (text);
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), levelPlot,
                    juce::Justification::centred);
        return;
    }

    // A point a pixel: the loudest of the steps under it for a level (a
    // transient keeps its height zoomed out), the mean for the difference.
    const auto size = (std::int64_t) detail.input.size();
    const auto stepsUnder = [this, size, &area] (float x)
    {
        const auto secondsOf = [&] (float px)
        { return viewFrom + (viewTo - viewFrom) * (double) ((px - area.getX()) / area.getWidth()); };
        const auto first = (std::int64_t) std::floor ((secondsOf (x) - detail.startSeconds) / detail.stepSeconds);
        const auto end = std::max (first + 1, (std::int64_t) std::ceil ((secondsOf (x + 1.0f) - detail.startSeconds) / detail.stepSeconds));
        return std::pair<std::int64_t, std::int64_t> { std::max<std::int64_t> (0, first), std::min (end, size) };
    };
    struct Line
    {
        juce::Path path;
        bool started = false;
        void add (float x, std::optional<float> y)
        {
            if (! y)
            {
                started = false;
                return;
            }
            if (started)
                path.lineTo (x, *y);
            else
                path.startNewSubPath (x, *y);
            started = true;
        }
    };
    Line input, output, compared, overlay, change, comparedChange;
    const auto showCompared = detail.compared.size() == detail.output.size() && compareTo != detailWith;
    for (auto x = std::floor (area.getX()); x < area.getRight(); x += 1.0f)
    {
        const auto [first, end] = stepsUnder (x);
        const auto mid = x + 0.5f;
        if (first >= end)
        {
            for (auto* line : { &input, &output, &compared, &overlay, &change, &comparedChange })
                line->add (mid, std::nullopt);
            continue;
        }
        // Zoomed in to less than a step a pixel, between the steps' centres
        // rather than in stairs.
        const auto midSeconds = viewFrom + (viewTo - viewFrom) * (double) ((mid - area.getX()) / area.getWidth());
        const auto most = [&] (const std::vector<float>& v) -> std::optional<float>
        {
            if ((std::int64_t) v.size() < end)
                return std::nullopt;
            if (end - first == 1)
            {
                const auto at = (midSeconds - detail.startSeconds) / detail.stepSeconds - 0.5;
                const auto i = std::clamp<std::int64_t> ((std::int64_t) std::floor (at), 0, (std::int64_t) v.size() - 1);
                const auto j = std::min<std::int64_t> (i + 1, (std::int64_t) v.size() - 1);
                const auto t = (float) std::clamp (at - (double) i, 0.0, 1.0);
                return v[(size_t) i] + (v[(size_t) j] - v[(size_t) i]) * t;
            }
            return *std::max_element (v.begin() + first, v.begin() + end);
        };
        // What the effect did where something plays: the mean of the steps.
        const auto meanChange = [&] (const std::vector<float>& after) -> std::optional<float>
        {
            if ((std::int64_t) after.size() < end)
                return std::nullopt;
            double sum = 0.0;
            int count = 0;
            for (auto i = first; i < end; ++i)
                if (detail.input[(size_t) i] > detailQuietDb)
                {
                    sum += after[(size_t) i] - detail.input[(size_t) i];
                    ++count;
                }
            return count > 0 ? std::optional<float> ((float) (sum / count)) : std::nullopt;
        };
        const auto toLevel = [this] (std::optional<float> db) { return db ? std::optional<float> (levelToY (*db)) : std::nullopt; };
        const auto toChange = [&] (std::optional<float> db) { return db ? std::optional<float> (differenceY (*db)) : std::nullopt; };
        input.add (mid, toLevel (most (detail.input)));
        output.add (mid, toLevel (most (detail.output)));
        overlay.add (mid, toLevel (most (detail.overlay)));
        change.add (mid, toChange (meanChange (detail.output)));
        if (showCompared)
        {
            compared.add (mid, toLevel (most (detail.compared)));
            comparedChange.add (mid, toChange (meanChange (detail.compared)));
        }
    }

    g.saveState();
    g.reduceClipRegion (levelPlot.toNearestInt());
    g.setColour (inputColour.brighter (0.6f));
    g.strokePath (input.path, juce::PathStrokeType (1.2f));
    g.setColour (overlayColour.withAlpha (0.8f));
    g.strokePath (overlay.path, juce::PathStrokeType (1.0f));
    g.setColour (outputColour.withAlpha (0.4f));
    g.strokePath (compared.path, juce::PathStrokeType (1.0f));
    g.setColour (outputColour);
    g.strokePath (output.path, juce::PathStrokeType (1.6f));
    g.restoreState();

    g.saveState();
    g.reduceClipRegion (difference.toNearestInt());
    g.setColour (outputColour.withAlpha (0.4f));
    g.strokePath (comparedChange.path, juce::PathStrokeType (1.0f));
    g.setColour (outputColour);
    g.strokePath (change.path, juce::PathStrokeType (1.4f));
    g.restoreState();

    // Where the song is now.
    if (const auto x = timeToX (playhead); x >= area.getX() && x <= area.getRight())
    {
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.drawVerticalLine ((int) x, levelPlot.getY(), levelPlot.getBottom());
        g.drawVerticalLine ((int) x, difference.getY(), difference.getBottom());
    }

    auto legend = juce::Rectangle<float> (area.getX(), area.getBottom() + 14.0f, area.getWidth() - 70.0f, legendHeight);
    drawKey (g, legend, inputColour.brighter (0.6f), TRANS ("Input"), true);
    drawKey (g, legend, outputColour, TRANS ("Output"), true);
    if (showCompared)
        drawKey (g, legend, outputColour.withAlpha (0.4f), pinned ? TRANS ("Pinned") : TRANS ("Before the knob move"), true);
    if (! detail.overlay.empty())
        drawKey (g, legend, overlayColour, TRANS ("Overlay"), true);
}

void DynamicsPreviewGraph::setHandles (DynamicsHandles h)
{
    handles = std::move (h);
    repaint();
}

bool DynamicsPreviewGraph::handlesUsable() const
{
    return ! detailed && (handles.isAvailable == nullptr || handles.isAvailable());
}

PreviewHandle* DynamicsPreviewGraph::handleFor (Grab grab)
{
    auto* handle = grab == Grab::threshold ? &handles.threshold
                 : grab == Grab::attack    ? &handles.attack
                 : grab == Grab::release   ? &handles.release
                                           : nullptr;
    return handle != nullptr && *handle ? handle : nullptr;
}

float DynamicsPreviewGraph::thresholdY() const
{
    // At the plot's edge while the axis is zoomed in elsewhere, to be
    // dragged back from there.
    const auto area = plotArea();
    return handles.threshold ? juce::jlimit (area.getY(), area.getBottom(), levelToY (handles.threshold.value())) : area.getY();
}

std::pair<double, double> DynamicsPreviewGraph::timeAnchors() const
{
    const auto from = window.fromSeconds, to = window.toSeconds;
    // With no reduction to measure from: the window's first beat, and
    // halfway on.
    std::pair<double, double> anchors { from, from + (to - from) * 0.5 };
    if (shown.reductionDb.empty() || shown.step <= 0 || shown.sampleRate <= 0.0)
        return anchors;

    // From the gain reduction drawn above: the span it takes to swing in
    // to its deepest in the window is the attack's work, and the recovery
    // after that the release's. So the attack is measured from where that
    // swing starts and the release from its deepest point, and each span
    // lies over the part of the picture it shapes.
    const auto stepSeconds = (double) shown.step / shown.sampleRate;
    const auto size = (int) shown.reductionDb.size();
    const auto indexOf = [&] (double seconds) { return juce::jlimit (0, size, (int) std::ceil ((seconds - shown.startSeconds) / stepSeconds)); };
    const auto first = indexOf (from), end = indexOf (to);
    if (end - first < 2)
        return anchors;

    auto deepest = first;
    for (auto i = first; i < end; ++i)
        if (shown.reductionDb[(size_t) i] > shown.reductionDb[(size_t) deepest])
            deepest = i;
    auto least = shown.reductionDb[(size_t) first];
    for (auto i = first; i <= deepest; ++i)
        least = std::min (least, shown.reductionDb[(size_t) i]);
    const auto swing = shown.reductionDb[(size_t) deepest] - least;
    if (swing < minimumSwingDb)
        return anchors;

    // The swing starts where it last stood near its foot.
    auto onset = deepest;
    while (onset > first && shown.reductionDb[(size_t) onset - 1] > least + swing * 0.1f)
        --onset;
    if (onset > first)
        --onset;

    const auto timeOf = [&] (int i) { return shown.startSeconds + stepSeconds * (double) i; };
    return { timeOf (onset), timeOf (deepest) };
}

std::optional<juce::Point<float>> DynamicsPreviewGraph::timeHandlePosition (Grab grab) const
{
    const auto& handle = grab == Grab::attack ? handles.attack : handles.release;
    if ((grab != Grab::attack && grab != Grab::release) || ! handle || ! hasWindow)
        return std::nullopt;

    const auto area = plotArea();
    const auto anchors = timeAnchors();
    const auto from = grab == Grab::attack ? anchors.first : anchors.second;
    const auto x = juce::jlimit (area.getX(), area.getRight(), timeToX (from + handle.value() * 0.001));
    // The attack's row above the release's, both clear of the top edge.
    const auto y = area.getY() + (grab == Grab::attack ? timeRowY : timeRowY + timeRowGap);
    return juce::Point<float> { x, y };
}

DynamicsPreviewGraph::Grab DynamicsPreviewGraph::grabAt (juce::Point<float> position) const
{
    if (! handlesUsable())
        return Grab::none;

    // The round handles first: they sit on the plot, and a line across all
    // of it would otherwise take every press near one.
    auto closest = Grab::none;
    auto closestDistance = handleGrabRadius;
    for (const auto grab : { Grab::attack, Grab::release })
        if (const auto at = timeHandlePosition (grab))
            if (const auto distance = at->getDistanceFrom (position); distance < closestDistance)
            {
                closest = grab;
                closestDistance = distance;
            }
    if (closest != Grab::none)
        return closest;

    const auto area = plotArea();
    if (handles.threshold && position.x >= area.getX() - 4.0f && position.x <= area.getRight() + 8.0f
        && std::abs (position.y - thresholdY()) <= lineGrabDistance)
        return Grab::threshold;
    return Grab::none;
}

void DynamicsPreviewGraph::paintHandles (juce::Graphics& g)
{
    if (! handlesUsable())
        return;

    const auto area = plotArea();
    const auto active = [this] (Grab grab) { return grab == dragged || (dragged == Grab::none && grab == hovered); };

    if (handles.threshold)
    {
        const auto y = thresholdY();
        const auto on = active (Grab::threshold);
        g.setColour (thresholdColour.withAlpha (on ? 1.0f : 0.8f));
        if (on)
            g.fillRect (juce::Rectangle<float> (area.getX(), y - 1.0f, area.getWidth(), 2.0f));
        else if (levels.contains (handles.threshold.value()))
        {
            const float dashes[] { 6.0f, 4.0f };
            g.drawDashedLine ({ area.getX(), y, area.getRight(), y }, dashes, 2, 1.0f);
        }
        // A grip at the right, so the line looks like the thing it is to drag.
        g.fillRoundedRectangle (juce::Rectangle<float> (14.0f, on ? 8.0f : 6.0f).withCentre ({ area.getRight() + 2.0f, y }), 2.0f);
        // Its value over it at the right (under it at the plot's top), on a
        // backing so the levels under it do not scramble it.
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        const auto value = handles.threshold.valueText != nullptr ? handles.threshold.valueText() : juce::String();
        const auto valueWidth = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), value) + 8.0f;
        const auto label = juce::Rectangle<float> (area.getRight() - 8.0f - valueWidth,
                                                   y - 17.0f >= area.getY() ? y - 17.0f : y + 2.0f, valueWidth, 15.0f);
        g.setColour (background.withAlpha (0.75f));
        g.fillRoundedRectangle (label, 2.0f);
        g.setColour (thresholdColour);
        g.drawText (value, label, juce::Justification::centred);
    }

    const auto anchors = timeAnchors();
    for (const auto grab : { Grab::attack, Grab::release })
    {
        const auto at = timeHandlePosition (grab);
        if (! at)
            continue;
        const auto colour = grab == Grab::attack ? attackColour : releaseColour;
        const auto startX = juce::jlimit (area.getX(), area.getRight(),
                                          timeToX (grab == Grab::attack ? anchors.first : anchors.second));
        const auto on = active (grab);

        // The span: from where it is measured to the handle, with a tick at
        // its start.
        g.setColour (colour.withAlpha (on ? 1.0f : 0.85f));
        g.fillRect (juce::Rectangle<float> (startX, at->y - 1.0f, std::max (1.0f, at->x - startX), 2.0f));
        g.fillRect (juce::Rectangle<float> (startX - 1.0f, at->y - 6.0f, 2.0f, 12.0f));

        g.setColour (colour.withAlpha (on ? 0.35f : 0.2f));
        g.fillEllipse (juce::Rectangle<float> (handleRadius * 3.0f, handleRadius * 3.0f).withCentre (*at));
        g.setColour (colour);
        g.fillEllipse (juce::Rectangle<float> (handleRadius * 2.0f, handleRadius * 2.0f).withCentre (*at));
        g.setColour (background);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (grab == Grab::attack ? "A" : "R", juce::Rectangle<float> (handleRadius * 2.0f, handleRadius * 2.0f).withCentre (*at),
                    juce::Justification::centred);
    }

    // What the pointer has, spelled out, as the EQ says its band's: at the
    // plot's bottom left, away from the top where the handles are and a
    // finger on one would cover it.
    const auto shownGrab = dragged != Grab::none ? dragged : hovered;
    if (auto* handle = handleFor (shownGrab))
    {
        // The knobs' names, which stay English as every parameter name does.
        const juce::String name = shownGrab == Grab::threshold ? "Threshold"
                                : shownGrab == Grab::attack    ? "Attack"
                                                               : "Release";
        const auto description = name + "  " + (handle->valueText != nullptr ? handle->valueText() : juce::String());
        g.setFont (uiFont (fonts::normal, juce::Font::bold));
        const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), description) + 14.0f;
        const auto box = juce::Rectangle<float> (area.getX() + 4.0f, area.getBottom() - 24.0f, width, 20.0f);
        g.setColour (background.withAlpha (0.85f));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (shownGrab == Grab::threshold ? thresholdColour
                   : shownGrab == Grab::attack    ? attackColour
                                                  : releaseColour);
        g.drawText (description, box, juce::Justification::centred);
    }
}

void DynamicsPreviewGraph::zoomAround (float x, double factor)
{
    if (detail.input.empty())
        return;
    const auto area = plotArea();
    const auto dataFrom = detail.startSeconds, dataTo = detail.endSeconds();
    const auto at = viewFrom + (viewTo - viewFrom) * (double) ((x - area.getX()) / area.getWidth());
    const auto span = juce::jlimit (detailMinSpan, std::max (detailMinSpan, dataTo - dataFrom), (viewTo - viewFrom) * factor);
    const auto ratio = (at - viewFrom) / std::max (1.0e-9, viewTo - viewFrom);
    viewFrom = juce::jlimit (dataFrom, std::max (dataFrom, dataTo - span), at - span * ratio);
    viewTo = viewFrom + span;
    viewHeld = true;
    repaint();
}

void DynamicsPreviewGraph::mouseDown (const juce::MouseEvent& e)
{
    dragFromX = e.position.x;
    dragFromY = e.position.y;
    dragViewFrom = viewFrom;
    dragLevelsLow = levels.low;

    dragged = grabAt (e.position);
    if (auto* handle = handleFor (dragged))
    {
        dragStartValue = handle->value();
        if (handle->beginGesture != nullptr)
            handle->beginGesture();
        repaint();
    }
}

void DynamicsPreviewGraph::mouseDrag (const juce::MouseEvent& e)
{
    if (auto* handle = handleFor (dragged); handle != nullptr && handlesUsable())
    {
        float value = 0.0f;
        if (dragged == Grab::threshold)
        {
            // As far as the pointer has moved, so a grab a few pixels off
            // the line, or of one past the plot's edge, does not jump it.
            value = dragStartValue + yToLevel (e.position.y) - yToLevel (dragFromY);
        }
        else
        {
            // Times by ratio, not by the axis: the half bar is about a
            // second across, so a pixel there is a few milliseconds, coarser
            // than an attack is set in. Sideways by this much doubles or
            // halves it, as fine at 1 ms as at 100.
            value = dragStartValue * std::exp2 ((e.position.x - dragFromX) / timeDragPixelsPerDoubling);
        }
        handle->setValue (juce::jlimit (handle->minimum, handle->maximum, value));
        repaint();
        return;
    }

    // The plot itself: the levels scroll with the pointer, and the detail's
    // stretch of time.
    if (! levels.isFull())
    {
        levels.scrollTo (dragLevelsLow + (e.position.y - dragFromY) * levels.span() / levelsArea().getHeight());
        repaint();
    }
    if (! detailed || detail.input.empty())
        return;
    const auto span = viewTo - viewFrom;
    const auto dataFrom = detail.startSeconds, dataTo = detail.endSeconds();
    viewFrom = juce::jlimit (dataFrom, std::max (dataFrom, dataTo - span),
                             dragViewFrom - span * (double) ((e.position.x - dragFromX) / plotArea().getWidth()));
    viewTo = viewFrom + span;
    viewHeld = true;
    repaint();
}

void DynamicsPreviewGraph::mouseUp (const juce::MouseEvent& e)
{
    if (auto* handle = handleFor (dragged); handle != nullptr && handle->endGesture != nullptr && handlesUsable())
        handle->endGesture();
    dragged = Grab::none;
    hovered = grabAt (e.position);
    repaint();
}

void DynamicsPreviewGraph::mouseMove (const juce::MouseEvent& e)
{
    if (const auto now = grabAt (e.position); now != hovered)
    {
        hovered = now;
        setMouseCursor (now == Grab::threshold ? juce::MouseCursor::UpDownResizeCursor
                        : now != Grab::none    ? juce::MouseCursor::LeftRightResizeCursor
                                               : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void DynamicsPreviewGraph::mouseExit (const juce::MouseEvent&)
{
    if (hovered != Grab::none)
    {
        hovered = Grab::none;
        repaint();
    }
}

void DynamicsPreviewGraph::mouseDoubleClick (const juce::MouseEvent& e)
{
    // On a handle: its default, as a knob's double-click gives. Inside the
    // gesture the press that made this a double-click began, so it is one
    // undo step with it.
    if (auto* handle = handleFor (grabAt (e.position)); handle != nullptr && handlesUsable())
    {
        if (const auto value = handle->defaultValue != nullptr ? handle->defaultValue() : std::nullopt)
        {
            if (handle->beginGesture != nullptr)
                handle->beginGesture();
            handle->setValue (juce::jlimit (handle->minimum, handle->maximum, *value));
            if (handle->endGesture != nullptr)
                handle->endGesture();
            repaint();
        }
        return;
    }

    levels = {};
    updateZoomButtons();
    repaint();
    if (! detailed)
        return;
    viewHeld = false;
    recompute();
}

void DynamicsPreviewGraph::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto factor = std::pow (2.0, (double) -wheel.deltaY * 2.0);
    if (! detailed || e.mods.isCommandDown())
        zoomLevelsAround (yToLevel (e.position.y), (float) factor);
    else
        zoomAround (e.position.x, factor);
}

void DynamicsPreviewGraph::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    if (scale <= 0.0f)
        return;
    if (detailed)
        zoomAround (e.position.x, 1.0 / (double) scale);
    else
        zoomLevelsAround (yToLevel (e.position.y), 1.0f / scale);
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
    after = {};
    beside = {};
    shownWith.clear();
    shownGeneration = -1;
    shownFrom = -1.0;
    afterStale = besideStale = true;
}

bool SpectrumPreview::update (std::span<const float> parameters)
{
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    if (signals == nullptr || signals->input.empty() || previewer == nullptr)
    {
        const auto had = ! input.empty() || after.frames > 0;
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
                    || ! juce::exactlyEqual (next.toSeconds, window.toSeconds) || after.frames == 0;
    if (! moved && values == shownWith)
        return true;   // the playhead's line moved

    window = next;
    binHz = rate / (2.0 * numBins);
    const auto from = (std::int64_t) std::llround (window.fromSeconds * rate) - signals.start;
    const auto to = (std::int64_t) std::llround (window.toSeconds * rate) - signals.start;
    if (moved)
    {
        beside = signals.overlay.empty() ? plugins::Spectrogram()
                                         : plugins::spectrogram (signals.overlay, from, to, spectrogramFrames, spectrogramWindow, numBins);
        besideStale = true;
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

    // The track beside it, laid over those: one colour none of them is,
    // clearer the louder, and nothing at all where it is quiet, so what is
    // under it still reads.
    juce::Colour besideColour (float proportion)
    {
        const auto loud = juce::jlimit (0.0f, 1.0f, (proportion - 0.35f) / 0.6f);
        return juce::Colour (0xff3fe0ff).withAlpha (0.8f * loud);
    }

    // The levels the spectrogram's colours span.
    constexpr float spectrogramFloorDb = -84.0f, spectrogramTopDb = -12.0f;

    // A spectrogram as an image a column per pixel column of the axis it is
    // drawn on (frequency through `hzOf`) and a row per frame: a column a
    // bin's width or more averages its bins' power; a narrower one, in the
    // low end, reads between the two bins about it, so the low end is
    // smooth rather than blocks.
    juce::Image spectrogramImage (const plugins::Spectrogram& s, double binHz, int width,
                                  const std::function<float (float)>& hzOf, juce::Colour (*colourOf) (float))
    {
        juce::Image image (juce::Image::ARGB, std::max (1, width), std::max (1, s.frames), true);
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
                pixels.setPixelColour (x, f, colourOf ((db - spectrogramFloorDb) / (spectrogramTopDb - spectrogramFloorDb)));
            }
        }
        return image;
    }
} // namespace

void SpectrumPreview::paintSpectrogram (juce::Graphics& g, juce::Rectangle<float> area,
                                        const std::function<float (float)>& hzToX) const
{
    const auto panel = area.withTrimmedTop (6.0f).withTrimmedBottom (6.0f);
    if (panel.isEmpty())
        return;
    g.setColour (background);
    g.fillRect (panel);
    if (after.frames == 0 || source == nullptr)
    {
        g.setColour (text);
        g.setFont (uiFont (fonts::small));
        const auto status = source != nullptr ? source->getStatus() : juce::String();
        g.drawText (status.isNotEmpty() ? status : TRANS ("Nothing plays into this effect"), panel,
                    juce::Justification::centred);
        return;
    }

    // The axis back from pixels to hertz, by inverting hzToX's log scale
    // from two of its points.
    const auto x20 = hzToX (20.0f), x20k = hzToX (20000.0f);
    const auto hzOf = [&] (float column)
    { return 20.0f * std::pow (1000.0f, (panel.getX() + column - x20) / std::max (1.0f, x20k - x20)); };
    const auto width = (int) std::ceil (panel.getWidth());
    if (afterStale || width != imageWidth)
        afterImage = spectrogramImage (after, binHz, width, hzOf, spectrogramColour);
    if (beside.frames > 0 && (besideStale || width != imageWidth))
        besideImage = spectrogramImage (beside, binHz, width, hzOf, besideColour);
    afterStale = besideStale = false;
    imageWidth = width;

    g.setFont (uiFont (fonts::small));
    const auto span = std::max (1.0e-6, window.toSeconds - window.fromSeconds);
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.drawImage (afterImage, panel, juce::RectanglePlacement::stretchToFit);
    if (beside.frames > 0)
        g.drawImage (besideImage, panel, juce::RectanglePlacement::stretchToFit);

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

    // Which colour is which, in the top left corner, once there are two.
    if (beside.frames > 0)
    {
        const auto widthOf = [&g] (const juce::String& name)
        { return 13.0f + (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), name) + 10.0f; };
        const auto outputName = TRANS ("Output"), overlayName = TRANS ("Overlay");
        auto row = juce::Rectangle<float> (panel.getX() + 4.0f, panel.getY() + 3.0f, widthOf (outputName) + widthOf (overlayName), 14.0f);
        g.setColour (background.withAlpha (0.75f));
        g.fillRect (row.expanded (2.0f, 1.0f));
        drawKey (g, row, spectrogramColour (0.75f), outputName);
        drawKey (g, row, besideColour (1.0f).withAlpha (1.0f), overlayName);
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
