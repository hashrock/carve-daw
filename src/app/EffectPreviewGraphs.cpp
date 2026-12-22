#include "EffectPreviewGraphs.h"

#include <algorithm>
#include <cmath>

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
    const juce::Colour sidechainColour { 0xfff0a8dc };

    // The Foresight badge's, and the level under which what is ahead is
    // silence to it.
    const juce::Colour foresightFrom { 0xff4f5fe8 }, foresightTo { 0xff9a4fe0 };
    constexpr float silentDb = -90.0f;

    // The gain reduction the top half of the plot covers with all of the
    // level axis (LevelRange) shown; zoomed in, less, in step with it.
    constexpr float maxReductionDb = 24.0f;
    // A press of a zoom button, and the buttons' size.
    constexpr float zoomStep = 1.5f;
    constexpr int zoomButtonWidth = isTouchUi ? 40 : 24, zoomButtonHeight = isTouchUi ? 32 : 20;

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

    float peakDb (std::span<const float> x)
    {
        float peak = 0.0f;
        for (auto s : x)
            peak = std::max (peak, std::abs (s));
        return peak > 1.0e-6f ? 20.0f * std::log10 (peak) : -120.0f;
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

void DynamicsPreviewGraph::setWorking (bool now)
{
    if (now == isTimerRunning())
        return;

    if (! now)
    {
        stopTimer();
        return;
    }
    startTimerHz (30);
    recompute();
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
        shown = {};
        overlayDb.clear();
        sidechainDb.clear();
        repaint();
        return;
    }

    if (values == shownWith && generation == shownGeneration && sameWindow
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
    const auto warmUp = (std::int64_t) (plugins::dynamicsWarmUpSeconds * rate);
    const auto* band = bands.empty() ? nullptr : &bands[(size_t) shownBand];
    std::vector<float> bandIn;
    if (band != nullptr && band->band > 0)
    {
        previewer->listenTo (band->band, true);
        bandIn = plugins::previewOutput (*previewer, values, rate, signals->input, {}, start, end, warmUp);
    }
    if (band != nullptr)
        previewer->listenTo (band->band, false);

    shown = plugins::previewDynamics (*previewer, values, rate, signals->input, signals->sidechain, start, end, warmUp, step);
    shown.startSeconds += (double) signals->start / rate;

    const auto peaksOf = [start, end, step] (std::span<const float> x)
    {
        std::vector<float> peaks;
        const auto size = (std::int64_t) x.size();
        for (auto at = std::max<std::int64_t> (0, start); at < std::min (end, size); at += step)
            peaks.push_back (peakDb (x.subspan ((size_t) at, (size_t) std::min<std::int64_t> (step, size - at))));
        return peaks;
    };
    if (! bandIn.empty())
    {
        shown.inputDb.clear();
        for (size_t at = 0; at < bandIn.size(); at += (size_t) step)
            shown.inputDb.push_back (peakDb (std::span<const float> (bandIn).subspan (at, std::min ((size_t) step, bandIn.size() - at))));
    }

    // The same track twice would be two lines the detector's gain apart.
    const auto overlay = source->getOverlay();
    overlayDb = ! signals->sidechain.empty() && overlay == source->getSidechainSource() ? std::vector<float>()
                                                                                          : peaksOf (signals->overlay);
    // A band that hears itself has nothing to do with the sidechain.
    const auto hears = band == nullptr || band->hearsSidechain == nullptr || band->hearsSidechain();
    sidechainDb = hears ? peaksOf (signals->sidechain) : std::vector<float>();

    shownWith = std::move (values);
    shownGeneration = generation;
    repaint();
}

juce::Rectangle<float> DynamicsPreviewGraph::plotArea() const
{
    // Room on the left for the levels, on the right for the last beat's
    // label, and under it for the beats.
    return getLocalBounds().withTrimmedTop (bands.empty() ? 0 : bandRowHeight).toFloat().reduced (8.0f, 6.0f).withTrimmedLeft (22.0f).withTrimmedRight (12.0f)
        .withTrimmedBottom (14.0f);
}

void DynamicsPreviewGraph::resized()
{
    // In the levels' bottom right corner; the bottom left is where a held
    // handle is spelled out.
    auto zoom = plotArea().toNearestInt().reduced (4).removeFromBottom (zoomButtonHeight);
    zoomInButton.setBounds (zoom.removeFromRight (zoomButtonWidth));
    zoomOutButton.setBounds (zoom.removeFromRight (zoomButtonWidth));

    auto row = getLocalBounds().removeFromTop (bandRowHeight).reduced (8, 3).withTrimmedLeft (22).withTrimmedRight (12);
    for (size_t i = 0; i < bandButtons.size(); ++i)
        bandButtons[i]->setBounds (row.removeFromLeft (row.getWidth() / (int) (bandButtons.size() - i)));
}

float DynamicsPreviewGraph::levelToY (float db) const
{
    const auto area = plotArea();
    // A level over the axis' top runs along it rather than out of sight.
    return juce::jmap (std::min (LevelRange::topDb, db), levels.low, levels.high, area.getBottom(), area.getY());
}

float DynamicsPreviewGraph::yToLevel (float y) const
{
    const auto area = plotArea();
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
    const auto area = plotArea();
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
    const auto detectorGain = handles.detectorGainDb != nullptr && handlesUsable() ? handles.detectorGainDb() : 0.0f;
    juce::Path output, overlayLine, sidechainLine, reduction;
    bool outputStarted = false, overlayStarted = false, sidechainStarted = false;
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
        if (const auto db = peakOver (sidechainDb, from, to))
            addTo (sidechainLine, sidechainStarted, levelToY (*db + detectorGain));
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

    // Over the reduction, as it is what the threshold is set against.
    g.setColour (sidechainColour);
    g.strokePath (sidechainLine, juce::PathStrokeType (1.2f));
    g.restoreState();

    // Where the song is now.
    const auto x = timeToX (playhead);
    if (x >= area.getX() && x <= area.getRight())
    {
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.drawVerticalLine ((int) x, area.getY(), area.getBottom());
    }

    paintReduction (g);
    paintHandles (g);
}

// The most it pulls down in the window, small, beside the zoom buttons: the
// one corner no handle, and no held handle's value, is drawn in.
void DynamicsPreviewGraph::paintReduction (juce::Graphics& g) const
{
    float most = 0.0f;
    for (auto r : shown.reductionDb)
        most = std::max (most, r);

    const auto reading = "GR " + juce::String (most < 0.05f ? 0.0f : -most, 1) + " dB";
    g.setFont (uiFont (fonts::small));
    const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), reading) + 10.0f;
    const auto box = juce::Rectangle<float> (width, 16.0f)
                         .withRightX ((float) zoomOutButton.getX() - 6.0f)
                         .withBottomY ((float) zoomOutButton.getBottom() - 2.0f);
    g.setColour (background.withAlpha (0.75f));
    g.fillRoundedRectangle (box, 3.0f);
    g.setColour (reductionColour.brighter (0.35f));
    g.drawText (reading, box, juce::Justification::centred);
}

void DynamicsPreviewGraph::setHandles (DynamicsHandles h)
{
    handles = std::move (h);
    repaint();
}

void DynamicsPreviewGraph::setBands (std::vector<DynamicsBand> b)
{
    bands = std::move (b);
    bandButtons.clear();
    for (size_t i = 0; i < bands.size(); ++i)
    {
        auto button = std::make_unique<juce::TextButton> (bands[i].name);
        button->setColour (juce::TextButton::buttonOnColourId, inputColour.brighter (0.35f));
        button->setColour (juce::TextButton::textColourOnId, juce::Colours::white);
        button->setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                                   | (i + 1 < bands.size() ? juce::Button::ConnectedOnRight : 0));
        button->onClick = [this, i] { showBand ((int) i); };
        addAndMakeVisible (*button);
        bandButtons.push_back (std::move (button));
    }
    resized();
    showBand (0);
}

void DynamicsPreviewGraph::showBand (int index)
{
    if (index < 0 || (size_t) index >= bands.size())
        return;

    shownBand = index;
    for (size_t i = 0; i < bandButtons.size(); ++i)
        bandButtons[i]->setToggleState ((int) i == index, juce::dontSendNotification);
    hovered = dragged = Grab::none;
    setHandles (bands[(size_t) index].handles);
    // The settings are the same; what is drawn from them is not.
    shownWith.clear();
    recompute();
}

bool DynamicsPreviewGraph::handlesUsable() const
{
    return handles.isAvailable == nullptr || handles.isAvailable();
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

void DynamicsPreviewGraph::mouseDown (const juce::MouseEvent& e)
{
    dragFromX = e.position.x;
    dragFromY = e.position.y;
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
        // At once, not at the next tick: the picture follows the hand.
        recompute();
        return;
    }

    // The plot itself: the levels scroll with the pointer.
    if (! levels.isFull())
    {
        levels.scrollTo (dragLevelsLow + (e.position.y - dragFromY) * levels.span() / plotArea().getHeight());
        repaint();
    }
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
}

void DynamicsPreviewGraph::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    zoomLevelsAround (yToLevel (e.position.y), std::exp2 (-wheel.deltaY * 2.0f));
}

void DynamicsPreviewGraph::mouseMagnify (const juce::MouseEvent& e, float scale)
{
    if (scale > 0.0f)
        zoomLevelsAround (yToLevel (e.position.y), 1.0f / scale);
}

//==============================================================================
SpectrogramPreview::SpectrogramPreview (std::shared_ptr<EffectPreviewFeed> s, std::unique_ptr<plugins::EffectPreviewer> p)
    : source (std::move (s)), previewer (std::move (p))
{
}

void SpectrogramPreview::clear()
{
    after = {};
    beside = {};
    clashes = {};
    for (auto& d : ducking)
        d.clear();
    shownWith.clear();
    shownGeneration = -1;
    afterStale = besideStale = true;
}

void SpectrogramPreview::update (std::span<const float> parameters)
{
    const auto held = source != nullptr ? source->getSignals() : nullptr;
    if (held == nullptr || held->input.empty() || previewer == nullptr)
    {
        clear();
        return;
    }

    const auto& signals = *held;
    const std::vector<float> values (parameters.begin(), parameters.end());
    const auto generation = source->getGeneration();
    const auto rate = signals.sampleRate;
    playhead = source->getPlayheadSeconds();

    // The bar holding the playhead: it stands while the playhead crosses
    // it (only the playhead's line moves) and jumps a bar at a time.
    const auto next = plugins::beatWindowAt (*source, playhead, 1);
    const auto moved = generation != shownGeneration || ! juce::exactlyEqual (next.fromSeconds, window.fromSeconds)
                    || ! juce::exactlyEqual (next.toSeconds, window.toSeconds) || after.frames == 0;
    if (! moved && values == shownWith)
        return;   // only the playhead's line moved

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
    for (auto& d : ducking)
        d.assign ((size_t) spectrogramFrames, 0.0f);
    const auto out = plugins::previewOutput (*previewer, values, rate, signals.input, signals.sidechain, outFrom, to + margin,
                                             (std::int64_t) ((signals.sidechain.empty() ? warmUpSeconds : sidechainWarmUpSeconds) * rate), [&] (std::int64_t at, int n)
    {
        // Each frame the block is in, or the one it is next to.
        const auto frameOf = [&] (std::int64_t sample) { return (double) (sample - from) / (double) (to - from) * spectrogramFrames; };
        const auto first = std::max (0, (int) std::floor (frameOf (at)));
        const auto last = std::min (spectrogramFrames - 1, (int) std::floor (frameOf (at + n - 1)));
        for (int band = 0; band < maxBands; ++band)
            for (int f = first; f <= last; ++f)
                ducking[(size_t) band][(size_t) f] = std::max (ducking[(size_t) band][(size_t) f], -previewer->bandReductionDb (band));
    });
    after = plugins::spectrogram (out, from - outFrom, to - outFrom, spectrogramFrames, spectrogramWindow, numBins);
    clashes = plugins::clashesOf (after, beside, binHz);

    shownWith = values;
    shownGeneration = generation;
    afterStale = true;
}

float SpectrogramPreview::clashBetween (double lowHz, double highHz) const
{
    auto sum = 0.0f;
    const auto bands = clashes.hz.size();
    for (size_t f = 0; f < (size_t) clashes.frames; ++f)
    {
        auto most = 0.0f;
        for (size_t b = 0; b < bands; ++b)
            if (clashes.hz[b] >= lowHz && clashes.hz[b] < highHz)
                most = std::max (most, clashes.amount[f * bands + b]);
        sum += most;
    }
    return sum / (float) std::max (1, clashes.frames);
}

std::span<const float> SpectrogramPreview::duckingOf (int band) const
{
    return ducking[(size_t) band];
}

float SpectrogramPreview::duckingNow (int band) const
{
    const auto& d = ducking[(size_t) band];
    const auto at = (playhead - window.fromSeconds) / std::max (1.0e-6, window.toSeconds - window.fromSeconds) * (double) d.size();
    return at >= 0.0 && at < (double) d.size() ? d[(size_t) at] : 0.0f;
}

float SpectrogramPreview::deepestDucking (int band) const
{
    const auto& d = ducking[(size_t) band];
    return d.empty() ? 0.0f : *std::max_element (d.begin(), d.end());
}

bool SpectrogramPreview::hasSidechain() const
{
    return source != nullptr && source->getSidechainSource().isNotEmpty();
}

void SpectrogramPreview::paintFrequencyLabels (juce::Graphics& g, juce::Rectangle<float> area,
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

    // The width the ear takes as one about `hz` (as plugins::clashesOf).
    double erbHz (double hz)  { return 24.7 * (1.0 + 0.00437 * hz); }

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

const juce::Colour SpectrogramPreview::clashColour { 0xffb6ff3c };

void SpectrogramPreview::paintClashes (juce::Graphics& g, juce::Rectangle<float> panel, int width,
                                       const std::function<float (float)>& hzOf) const
{
    const auto bands = (int) clashes.hz.size();
    if (bands < 2)
        return;

    if (afterStale || besideStale || clashImage.getWidth() != width)
    {
        clashImage = juce::Image (juce::Image::ARGB, width, clashes.frames, true);
        juce::Image::BitmapData pixels (clashImage, juce::Image::BitmapData::writeOnly);
        for (int x = 0; x < width; ++x)
        {
            const auto hz = hzOf ((float) x + 0.5f);
            const auto above = std::upper_bound (clashes.hz.begin(), clashes.hz.end(), hz);
            if (above == clashes.hz.begin() || above == clashes.hz.end())
                continue;
            const auto b = (int) (above - clashes.hz.begin()) - 1;
            const auto between = (hz - clashes.hz[(size_t) b]) / (clashes.hz[(size_t) b + 1] - clashes.hz[(size_t) b]);
            for (int f = 0; f < clashes.frames; ++f)
            {
                const auto* row = clashes.amount.data() + (size_t) f * (size_t) bands;
                // Nothing for a little: what is lit is worth a look.
                constexpr auto least = 0.25f;
                const auto most = row[b] + (row[b + 1] - row[b]) * between;
                if (most <= least)
                    continue;

                // Where in the band the sound is, not the whole width of it:
                // in the lows a band is as wide as a string's whole octave.
                const auto at = std::clamp ((double) hz / binHz, 0.0, (double) after.numBins - 1.001);
                const auto peakNear = [&] (const plugins::Spectrogram& s2)
                {
                    const auto* bins = s2.power.data() + (size_t) f * (size_t) s2.numBins;
                    const auto from = (int) std::max (0.0, at - 0.5 * erbHz (hz) / binHz);
                    const auto to = (int) std::min ((double) s2.numBins - 1.0, at + 0.5 * erbHz (hz) / binHz);
                    const auto peak = *std::max_element (bins + from, bins + to + 1);
                    const auto here = bins[(int) at] + (bins[(int) at + 1] - bins[(int) at]) * (float) (at - std::floor (at));
                    return peak > 0.0f ? here / peak : 0.0f;
                };
                const auto presence = std::sqrt (std::max (peakNear (after), peakNear (beside)));
                const auto amount = most * std::min (1.0f, presence * 1.6f);
                pixels.setPixelColour (x, f, clashColour.withAlpha (0.85f * juce::jlimit (0.0f, 1.0f, (amount - least) / 0.6f)));
            }
        }
    }
    g.drawImage (clashImage, panel, juce::RectanglePlacement::stretchToFit);

    // What the colour says, where the lows are seldom: the bottom right.
    const auto words = TRANS ("Likely to clash");
    g.setFont (uiFont (fonts::small));
    const auto textWidth = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), words);
    auto key = panel.reduced (4.0f).removeFromBottom (16.0f).removeFromRight (textWidth + 24.0f);
    g.setColour (background.withAlpha (0.8f));
    g.fillRoundedRectangle (key, 3.0f);
    g.setColour (clashColour);
    g.fillRoundedRectangle (key.removeFromLeft (18.0f).withSizeKeepingCentre (9.0f, 9.0f), 2.0f);
    g.setColour (text);
    g.drawText (words, key, juce::Justification::centredLeft);
}

void SpectrogramPreview::paint (juce::Graphics& g, juce::Rectangle<float> panel,
                                const std::function<float (float)>& hzToX) const
{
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

    g.setFont (uiFont (fonts::small));
    const auto span = std::max (1.0e-6, window.toSeconds - window.fromSeconds);
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.drawImage (afterImage, panel, juce::RectanglePlacement::stretchToFit);
    if (beside.frames > 0)
        g.drawImage (besideImage, panel, juce::RectanglePlacement::stretchToFit);
    paintClashes (g, panel, width, hzOf);
    afterStale = besideStale = false;
    imageWidth = width;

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

}

//==============================================================================
// What the call-out holds: the tooltip's words, wrapped.
class ForesightBadge::Explanation : public juce::Component
{
public:
    explicit Explanation (const juce::String& words)  { setWords (words); }

    void setWords (const juce::String& words)
    {
        if (words == getTitle())
            return;

        setTitle (words);
        juce::AttributedString string;
        string.append (words, uiFont (fonts::normal), juce::Colour (0xffd8d8dc));
        string.setLineSpacing (3.0f);
        layout.createLayout (string, (float) textWidth);
        setSize (textWidth + 2 * margin, juce::roundToInt (std::ceil (layout.getHeight())) + 2 * margin);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        layout.draw (g, getLocalBounds().reduced (margin).toFloat());
    }

private:
    static constexpr int textWidth = 300, margin = 8;
    juce::TextLayout layout;
};

ForesightBadge::ForesightBadge (plugins::EffectPreviewKind k) : kind (k)
{
    setTitle (name);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setShowing (false);
}

void ForesightBadge::setOn (bool now)
{
    on = now;
    setShowing (showing);
    if (auto* handler = getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::valueChanged);
}

void ForesightBadge::setShowing (bool now)
{
    showing = now;
    setTooltip (! on ? TRANS ("Off. On, it shows what this effect will do to the sound ahead, before it plays.")
                : ! showing ? TRANS ("Nothing ahead to show yet: no sound reaches this effect here, or it is still being worked out.")
                : kind == plugins::EffectPreviewKind::spectrum
                    ? TRANS ("Shows what this effect will do to the sound ahead: the bar at the playhead, worked out before it plays.")
                    : TRANS ("Shows what this effect will do to the sound ahead: the half bar at the playhead, worked out before it plays."));
    if (explanation != nullptr)
        explanation->setWords (getTooltip());
    repaint();
}

void ForesightBadge::explain()
{
    if (explanation != nullptr)
        return;

    // In the window, not over the desktop: on the iPad these windows are
    // views, and one of its own would not move with them.
    auto* parent = getTopLevelComponent();
    if (auto* window = dynamic_cast<juce::ResizableWindow*> (parent); window != nullptr && window->getContentComponent() != nullptr)
        parent = window->getContentComponent();

    auto words = std::make_unique<Explanation> (getTooltip());
    explanation = words.get();
    juce::CallOutBox::launchAsynchronously (std::move (words), parent->getLocalArea (this, getLocalBounds()), parent)
        .setDismissalMouseClicksAreAlwaysConsumed (true);
}

void ForesightBadge::mouseDown (const juce::MouseEvent& e)
{
    pressed = ! e.mods.isPopupMenu();
    if (! pressed)
        explain();
}

void ForesightBadge::mouseUp (const juce::MouseEvent& e)
{
    // Only a press that began here: one on the badge while its call-out is
    // open goes to closing that, and its release arrives once it is closed.
    if (std::exchange (pressed, false) && getLocalBounds().contains (e.getPosition()) && onPress != nullptr)
        onPress();
}

std::unique_ptr<juce::AccessibilityHandler> ForesightBadge::createAccessibilityHandler()
{
    struct Handler : juce::AccessibilityHandler
    {
        explicit Handler (ForesightBadge& b)
            : juce::AccessibilityHandler (b, juce::AccessibilityRole::toggleButton, actionsOf (b)), badge (b)
        {
        }

        static juce::AccessibilityActions actionsOf (ForesightBadge& b)
        {
            const auto press = [&b] { if (b.onPress != nullptr) b.onPress(); };
            return juce::AccessibilityActions().addAction (juce::AccessibilityActionType::press, press)
                                               .addAction (juce::AccessibilityActionType::toggle, press)
                                               .addAction (juce::AccessibilityActionType::showMenu, [&b] { b.explain(); });
        }

        juce::AccessibleState getCurrentState() const override
        {
            const auto state = juce::AccessibilityHandler::getCurrentState().withCheckable();
            return badge.isOn() ? state.withChecked() : state;
        }

        ForesightBadge& badge;
    };
    return std::make_unique<Handler> (*this);
}

int ForesightBadge::getPreferredWidth() const
{
    return juce::GlyphArrangement::getStringWidthInt (uiFont (fonts::small, juce::Font::bold), name) + 38;
}

void ForesightBadge::paint (juce::Graphics& g)
{
    // A pill in indigo to violet: no control here is either, the ones that
    // are on are amber, and they are all squarer. Dim while there is nothing
    // ahead to show; off, only its outline, in grey.
    const auto pill = getLocalBounds().toFloat().reduced (0.75f);
    const auto radius = pill.getHeight() * 0.5f;
    if (on)
    {
        const auto strength = showing ? 1.0f : 0.4f;
        g.setGradientFill ({ foresightFrom.withMultipliedAlpha (strength), pill.getX(), 0.0f,
                             foresightTo.withMultipliedAlpha (strength), pill.getRight(), 0.0f, false });
        g.fillRoundedRectangle (pill, radius);
    }
    else
    {
        g.setColour (text.withAlpha (0.5f));
        g.drawRoundedRectangle (pill, radius, 1.0f);
    }

    // An eye looking ahead: its pupil to the right, the way the song goes.
    const auto ink = on && showing ? juce::Colours::white : text;
    const auto eye = juce::Rectangle<float> (15.0f, 9.0f).withCentre ({ pill.getX() + 17.0f, pill.getCentreY() });
    juce::Path lids;
    lids.startNewSubPath (eye.getX(), eye.getCentreY());
    lids.quadraticTo (eye.getCentreX(), eye.getY() - 4.0f, eye.getRight(), eye.getCentreY());
    lids.quadraticTo (eye.getCentreX(), eye.getBottom() + 4.0f, eye.getX(), eye.getCentreY());
    lids.closeSubPath();
    g.setColour (ink);
    g.strokePath (lids, juce::PathStrokeType (1.4f));
    g.fillEllipse (juce::Rectangle<float> (4.6f, 4.6f).withCentre ({ eye.getCentreX() + 2.4f, eye.getCentreY() }));

    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText (name, pill.withTrimmedLeft (28.0f).withTrimmedRight (8.0f), juce::Justification::centredLeft);
}

//==============================================================================
PreviewedGraph::PreviewedGraph (std::unique_ptr<juce::Component> g, std::shared_ptr<EffectPreviewFeed> s,
                                plugins::EffectPreviewKind k)
    : kind (k), graph (std::move (g)), source (std::move (s)), badge (k)
{
    addAndMakeVisible (*graph);
    addAndMakeVisible (badge);
    badge.onPress = [this]
    {
        setOn (! isOn());
        if (onTurned != nullptr)
            onTurned (isOn());
    };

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

void PreviewedGraph::setHeights (int whenOn, int whenOff, std::function<void (bool)> tellPicture)
{
    heightOn = whenOn;
    heightOff = whenOff;
    pictureFollows = std::move (tellPicture);
}

void PreviewedGraph::setOn (bool now)
{
    badge.setOn (now);
    graph->setVisible (now || heightOff > 0);
    if (pictureFollows != nullptr)
        pictureFollows (now);
    updateWorking();

    // What needs the track turns with the parameters, and a window comes and
    // goes: neither says anything here.
    if (now ? windowSeen != nullptr : needsTrack != nullptr)
        startTimerHz (10);
    else
        stopTimer();
    showControls();
    resized();
}

void PreviewedGraph::followWindow (std::function<bool()> isSeen)
{
    windowSeen = std::move (isSeen);
    if (isOn() && windowSeen != nullptr)
        startTimerHz (10);
}

void PreviewedGraph::updateWorking()
{
    const auto now = isOn() && (windowSeen == nullptr || windowSeen());
    if (working == now)
        return;

    working = now;
    if (source != nullptr)
        source->setWanted (now);
    if (onWorking != nullptr)
        onWorking (now);
}

void PreviewedGraph::showControls()
{
    const auto picks = isOn() || (needsTrack != nullptr && needsTrack());
    overlayLabel.setText (isOn() ? TRANS ("Overlay") : TRANS ("Duck under"), juce::dontSendNotification);
    overlayLabel.setVisible (picks);
    overlay.setVisible (picks);
    status.setVisible (isOn());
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
        // With nothing to report, the strip names the track the detector hears
        // in the colour of its line.
        const auto heard = source->getSidechainSource();
        juce::String heardName;
        for (const auto& [id, name] : source->getTracks())
            if (id == heard)
                heardName = name;
        const auto showsHeard = source->getStatus().isEmpty() && heardName.isNotEmpty() && kind == plugins::EffectPreviewKind::dynamics;
        status.setText (showsHeard ? TRANS ("Sidechain: ") + heardName : source->getStatus(),
                        juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, showsHeard ? sidechainColour : text);
        const auto drawsOverlay = source->getOverlay().isNotEmpty()
                                  && (kind == plugins::EffectPreviewKind::spectrum || source->getOverlay() != source->getSidechainSource());
        // The name in the colour the track is drawn in: the one thing here
        // the picture does not label by itself.
        overlayLabel.setColour (juce::Label::textColourId, drawsOverlay ? overlayColour : text);
    }

    // On while there is sound ahead in the picture; a song with nothing in
    // it renders too, as silence, and shows nothing.
    const auto signals = source != nullptr ? source->getSignals() : nullptr;
    badge.setShowing (signals != nullptr && peakDb (signals->input) > silentDb);
}

void PreviewedGraph::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop (headerHeight).reduced (8, 3);
    badge.setBounds (header.removeFromRight (std::min (badge.getPreferredWidth(), header.getWidth())));
    header.removeFromRight (8);
    overlayLabel.setBounds (header.removeFromLeft (std::min (isOn() ? 60 : 80, header.getWidth())));
    overlay.setBounds (header.removeFromLeft (std::min (180, header.getWidth())));
    // What is left between them: the status is cut short before the badge is.
    status.setBounds (header);
    graph->setBounds (area);
}

void PreviewedGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);
}

} // namespace carve::app
