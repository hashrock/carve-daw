#include "EqualiserGraph.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "EffectWindowLayout.h"
#include "Fonts.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/plugin/RustPort.h"

namespace carve::app
{

namespace
{
    using Kernel = kernels::effects::Equaliser;

    // What the plot covers. The gain range is the plugin's own, so a handle
    // dragged to the top is a band at its limit rather than at the edge of a
    // picture that happens to end there.
    constexpr float minHz = Kernel::minFreq, maxHz = Kernel::maxFreq;
    constexpr float gainRangeDb = Kernel::maxGain;

    // Big enough that the band's number inside it is readable at the app's
    // minimum font size, which is what sets the size of the handle.
    constexpr float handleRadius = 8.5f;
    constexpr float handleGrabRadius = isTouchUi ? 24.0f : 14.0f;

    // How near an edge takes hold of it, and the least an edge's grip stands
    // off the centre: a narrow band still has a middle to take hold of.
    constexpr float edgeGrabDistance = isTouchUi ? 20.0f : 7.0f;
    constexpr float minimumGripOffset = isTouchUi ? 34.0f : 13.0f;

    const juce::Colour background { 0xff1c1c20 };
    const juce::Colour grid { 0xff32323a };
    const juce::Colour gridZero { 0xff4a4a54 };
    const juce::Colour curveColour { 0xffe0a24f };

    // A colour per band, so a handle, its strip and the part of the curve it
    // is responsible for read as the same thing.
    const juce::Colour bandColours[] { juce::Colour (0xff6fb7c9), juce::Colour (0xff7fc07f),
                                       juce::Colour (0xffd88fd8), juce::Colour (0xffe0a24f) };
    const char* const bandNames[] { "Low", "Mid 1", "Mid 2", "High" };

    constexpr int lowShelf = 0, highShelf = 3;

    void paintNumber (juce::Graphics& g, int band, juce::Point<float> centre, float alpha)
    {
        const auto disc = juce::Rectangle<float> (handleRadius * 2.0f, handleRadius * 2.0f).withCentre (centre);
        g.setColour (bandColours[band].withAlpha (alpha));
        g.fillEllipse (disc);
        g.setColour (background);
        g.setFont (uiFont (fonts::small, juce::Font::bold));
        g.drawText (juce::String (band + 1), disc, juce::Justification::centred);
    }
} // namespace

//==============================================================================
EqualiserGraph::EqualiserGraph (EqualiserSettings s) : settings (std::move (s))
{
    setWantsKeyboardFocus (false);
    startTimerHz (30);
}

void EqualiserGraph::setSpectrogram (std::unique_ptr<SpectrogramPreview> preview)
{
    spectrogram = std::move (preview);
    refresh();
}

void EqualiserGraph::refresh()
{
    if (spectrogram != nullptr && settings.values != nullptr)
        spectrogram->update (settings.values());
    repaint();
}

void EqualiserGraph::timerCallback()
{
    if (! isUsable())
    {
        setEnabled (false);
        stopTimer();
        return;
    }
    refresh();
}

double EqualiserGraph::rate() const
{
    return std::max (8000.0, settings.sampleRate != nullptr ? settings.sampleRate() : 44100.0);
}

//==============================================================================
juce::Rectangle<float> EqualiserGraph::plotArea() const
{
    // Given less than it wants (a window short of room), both pictures give
    // up their share. Room at the bottom for the frequencies.
    auto area = getLocalBounds().toFloat();
    if (spectrogram != nullptr)
        area = area.withHeight (area.getHeight() * (float) curveHeight / (float) preferredHeight);
    return area.reduced (8.0f, 6.0f).withTrimmedBottom (16.0f);
}

juce::Rectangle<float> EqualiserGraph::spectrogramArea() const
{
    if (spectrogram == nullptr)
        return {};
    return getLocalBounds().toFloat().reduced (8.0f, 6.0f).withTop (plotArea().getBottom() + 18.0f);
}

float EqualiserGraph::unboundedX (double hz) const
{
    const auto area = plotArea();
    return area.getX() + area.getWidth() * (float) (std::log (hz / minHz) / std::log ((double) maxHz / minHz));
}

double EqualiserGraph::unboundedHz (float x) const
{
    const auto area = plotArea();
    return minHz * std::pow ((double) maxHz / minHz, (double) ((x - area.getX()) / area.getWidth()));
}

float EqualiserGraph::frequencyToX (float hz) const
{
    return unboundedX (juce::jlimit (minHz, maxHz, hz));
}

float EqualiserGraph::gainToY (float db) const
{
    const auto area = plotArea();
    return area.getCentreY() - area.getHeight() * 0.5f * juce::jlimit (-1.0f, 1.0f, db / gainRangeDb);
}

juce::Point<float> EqualiserGraph::handlePosition (int band) const
{
    const auto& b = settings.bands[(size_t) band];
    return { frequencyToX (b.frequency.value()), gainToY (b.gain.value()) };
}

EqualiserGraph::Strip EqualiserGraph::stripFor (int band) const
{
    const auto& b = settings.bands[(size_t) band];
    const auto area = plotArea();
    const auto hz = b.frequency.value();
    const auto edges = eqBandEdges (hz, b.q.value(), rate());
    const auto within = [&area] (float x) { return juce::jlimit (area.getX(), area.getRight(), x); };

    Strip strip;
    strip.hasLow = band != lowShelf;
    strip.hasHigh = band != highShelf;
    strip.centre = frequencyToX (hz);
    strip.low = strip.hasLow ? within (unboundedX (edges.first)) : area.getX();
    strip.high = strip.hasHigh ? within (unboundedX (edges.second)) : area.getRight();
    strip.lowGrip = std::min (strip.low, strip.centre - minimumGripOffset);
    strip.highGrip = std::max (strip.high, strip.centre + minimumGripOffset);
    return strip;
}

EqualiserGraph::Grab EqualiserGraph::grabAt (juce::Point<float> position) const
{
    if (! isUsable())
        return {};

    if (! spectrogramArea().contains (position))
    {
        Grab closest;
        auto closestDistance = handleGrabRadius;
        for (int i = 0; i < (int) settings.bands.size(); ++i)
            if (const auto distance = handlePosition (i).getDistanceFrom (position); distance < closestDistance)
            {
                closest = { i, Part::handle };
                closestDistance = distance;
            }
        return closest;
    }

    // The strips lie over each other, so what is nearest has it: an edge
    // within reach, unless some band's centre is nearer still; then, of the
    // strips the pointer is in, the one whose centre is nearest.
    Grab edge, strip;
    auto edgeDistance = edgeGrabDistance;
    auto centreDistance = std::numeric_limits<float>::max(), stripDistance = centreDistance;
    for (int i = 0; i < (int) settings.bands.size(); ++i)
    {
        const auto s = stripFor (i);
        const auto toCentre = std::abs (position.x - s.centre);
        centreDistance = std::min (centreDistance, toCentre);

        if (position.x >= std::min (s.low, s.lowGrip) && position.x <= std::max (s.high, s.highGrip) && toCentre < stripDistance)
        {
            strip = { i, Part::strip };
            stripDistance = toCentre;
        }
        if (const auto d = std::abs (position.x - s.lowGrip); s.hasLow && d < edgeDistance)
        {
            edge = { i, Part::lowEdge };
            edgeDistance = d;
        }
        if (const auto d = std::abs (position.x - s.highGrip); s.hasHigh && d < edgeDistance)
        {
            edge = { i, Part::highEdge };
            edgeDistance = d;
        }
    }
    return edge && edgeDistance < centreDistance ? edge : strip;
}

//==============================================================================
void EqualiserGraph::paint (juce::Graphics& g)
{
    g.fillAll (background);

    const auto area = plotArea();
    const auto hzToX = [this] (float hz) { return frequencyToX (hz); };

    // The decades, plus the thirds inside them: the lines an ear looks for.
    for (float hz : { 20.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f })
    {
        const auto decade = juce::exactlyEqual (hz, 100.0f) || juce::exactlyEqual (hz, 1000.0f) || juce::exactlyEqual (hz, 10000.0f);
        g.setColour (decade ? gridZero : grid);
        g.drawVerticalLine ((int) frequencyToX (hz), area.getY(), area.getBottom());
    }
    SpectrogramPreview::paintFrequencyLabels (g, area, hzToX);

    for (float db : { -18.0f, -12.0f, -6.0f, 0.0f, 6.0f, 12.0f, 18.0f })
    {
        g.setColour (juce::exactlyEqual (db, 0.0f) ? gridZero : grid);
        g.drawHorizontalLine ((int) gainToY (db), area.getX(), area.getRight());
    }

    if (! isUsable())
        return;

    paintCurve (g);

    if (spectrogram != nullptr)
    {
        spectrogram->paint (g, spectrogramArea(), hzToX);
        paintStrips (g);
    }

    paintReadout (g);
}

void EqualiserGraph::paintCurve (juce::Graphics& g)
{
    const auto area = plotArea();
    const auto values = settings.values();
    const auto sampleRate = rate();

    // A point a pixel, from carve-core's port where the build has it (the
    // code the sound runs), else from the C++ kernel's own design.
    std::vector<float> xs, ys;
    for (float x = area.getX(); x <= area.getRight(); x += 1.0f)
        xs.push_back ((float) unboundedHz (x));

    ys.resize (xs.size());

    if (! kernels::portGraph (Kernel::info.xmlTypeName, "response", values, sampleRate, xs, ys))
        for (size_t i = 0; i < xs.size(); ++i)
            ys[i] = Kernel::responseDb (values, sampleRate, xs[i]);

    juce::Path path;
    for (size_t i = 0; i < xs.size(); ++i)
    {
        const juce::Point<float> p { area.getX() + (float) i, gainToY (ys[i]) };
        if (i == 0)
            path.startNewSubPath (p);
        else
            path.lineTo (p);
    }

    // Filled down to the zero line, which is what makes a cut read as a cut
    // rather than as a differently-shaped boost.
    auto filled = path;
    filled.lineTo (area.getRight(), gainToY (0.0f));
    filled.lineTo (area.getX(), gainToY (0.0f));
    filled.closeSubPath();
    g.setColour (curveColour.withAlpha (0.18f));
    g.fillPath (filled);
    g.setColour (curveColour);
    g.strokePath (path, juce::PathStrokeType (1.6f));

    const auto shown = dragged ? dragged : hovered;
    for (int i = 0; i < (int) settings.bands.size(); ++i)
    {
        const auto at = handlePosition (i);
        g.setColour (bandColours[i].withAlpha (i == shown.band ? 0.4f : 0.2f));
        g.fillEllipse (juce::Rectangle<float> (handleRadius * 3.0f, handleRadius * 3.0f).withCentre (at));
        paintNumber (g, i, at, 1.0f);
    }
}

void EqualiserGraph::paintStrips (juce::Graphics& g)
{
    const auto panel = spectrogramArea();
    if (panel.isEmpty())
        return;

    const juce::Graphics::ScopedSaveState saved (g);
    g.reduceClipRegion (panel.toNearestInt());

    const auto shown = dragged ? dragged : hovered;

    // One strip, its colour as strong as `on` says. Not held, hardly there:
    // the harmonics under it are what it is laid over.
    const auto paintStrip = [&] (int i, bool on)
    {
        const auto s = stripFor (i);
        const auto colour = bandColours[i];
        const auto fill = colour.withAlpha (on ? 0.2f : 0.045f);

        const auto strip = panel.withLeft (s.low).withRight (s.high);
        if (s.hasLow && s.hasHigh)
            g.setColour (fill);
        else
        {
            // A shelf: whole to the near foot of its slope, gone at the far one.
            const auto edge = s.hasHigh ? s.high : s.low;
            const auto foot = std::clamp (2.0f * s.centre - edge, panel.getX(), panel.getRight());
            g.setGradientFill ({ fill, foot, 0.0f, fill.withMultipliedAlpha (0.25f), edge, 0.0f, false });
        }
        g.fillRect (strip);

        const auto edgeLine = [&] (float x, float grip, Part part)
        {
            g.setColour (colour.withAlpha (on ? 0.9f : 0.22f));
            g.fillRect (juce::Rectangle<float> (on ? 1.5f : 1.0f, panel.getHeight()).withCentre ({ x, panel.getCentreY() }));
            if (! on)
                return;
            // The grip: where a drag for Q takes hold, joined to the edge
            // when that is too near the centre to be held there itself.
            const auto held = shown.part == part;
            if (std::abs (grip - x) > 1.0f)
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (std::min (x, grip), panel.getCentreY() - 0.75f,
                                                                        std::max (x, grip), panel.getCentreY() + 0.75f));
            const auto bar = juce::Rectangle<float> (held ? 8.0f : 6.0f, held ? 40.0f : 32.0f).withCentre ({ grip, panel.getCentreY() });
            g.setColour (background);
            g.fillRoundedRectangle (bar.expanded (1.5f), 4.0f);
            g.setColour (held ? colour.brighter (0.5f) : colour);
            g.fillRoundedRectangle (bar, 3.0f);
        };
        if (s.hasLow)
            edgeLine (s.low, s.lowGrip, Part::lowEdge);
        if (s.hasHigh)
            edgeLine (s.high, s.highGrip, Part::highEdge);

        // The centre, which the frequency is, under the band's number.
        g.setColour (colour.withAlpha (on ? 0.9f : 0.3f));
        const float dashes[] { 3.0f, 4.0f };
        g.drawDashedLine ({ s.centre, panel.getY() + 20.0f, s.centre, panel.getBottom() }, dashes, 2, 1.0f);
        paintNumber (g, i, { s.centre, panel.getY() + 11.0f }, on ? 1.0f : 0.6f);
    };

    for (int i = 0; i < (int) settings.bands.size(); ++i)
        if (i != shown.band)
            paintStrip (i, false);
    if (shown)
        paintStrip (shown.band, true);
}

void EqualiserGraph::paintReadout (juce::Graphics& g)
{
    const auto shown = dragged ? dragged : hovered;
    if (! shown)
        return;

    // All three, by whichever picture the band is held in: a strip shows how
    // wide it is and not how loud, a handle the other way round. Over the
    // spectrogram at its top, where a finger on the strip rarely is.
    const auto& band = settings.bands[(size_t) shown.band];
    const auto description = juce::String (bandNames[shown.band]) + "   " + band.frequency.valueText() + "   "
                           + band.gain.valueText() + "   Q " + band.q.valueText();

    g.setFont (uiFont (fonts::normal, juce::Font::bold));
    const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), description) + 16.0f;
    const auto onStrip = shown.part != Part::handle && spectrogram != nullptr;
    const auto within = onStrip ? spectrogramArea() : plotArea();
    auto box = juce::Rectangle<float> (width, 20.0f).withPosition (within.getX() + 4.0f, within.getY() + 2.0f);
    if (onStrip)
        box = box.withCentre ({ stripFor (shown.band).centre, within.getY() + 34.0f });
    box.setX (juce::jlimit (within.getX() + 2.0f, std::max (within.getX() + 2.0f, within.getRight() - width - 2.0f), box.getX()));

    g.setColour (background.withAlpha (0.88f));
    g.fillRoundedRectangle (box, 3.0f);
    g.setColour (bandColours[shown.band]);
    g.drawText (description, box, juce::Justification::centred);
}

//==============================================================================
void EqualiserGraph::beginDrag (Grab grab)
{
    dragged = grab;
    auto& band = settings.bands[(size_t) grab.band];
    const auto begin = [] (const PreviewHandle& h)
    {
        if (h.beginGesture != nullptr)
            h.beginGesture();
    };

    // Both gestures of a move before either value: each starts an undo step,
    // and an empty one is none, so the drag is one.
    if (grab.isEdge())
        begin (band.q);
    else
    {
        begin (band.frequency);
        begin (band.gain);
    }
}

void EqualiserGraph::endDrag()
{
    if (! dragged)
        return;
    auto& band = settings.bands[(size_t) dragged.band];
    const auto end = [] (const PreviewHandle& h)
    {
        if (h.endGesture != nullptr)
            h.endGesture();
    };
    if (dragged.isEdge())
        end (band.q);
    else
    {
        end (band.gain);
        end (band.frequency);
    }
    dragged = {};
}

void EqualiserGraph::mouseDown (const juce::MouseEvent& e)
{
    // A second finger does not take the drag over.
    if (dragged)
        return;

    const auto grab = grabAt (e.position);
    if (! grab)
        return;

    const auto& band = settings.bands[(size_t) grab.band];
    const auto hz = band.frequency.value();
    dragFrom = e.position;
    startX = frequencyToX (hz);
    startGain = band.gain.value();
    const auto edges = eqBandEdges (hz, band.q.value(), rate());
    startEdgeX = unboundedX (grab.part == Part::lowEdge ? edges.first : edges.second);
    beginDrag (grab);
    repaint();
}

void EqualiserGraph::mouseDrag (const juce::MouseEvent& e)
{
    if (! dragged || ! isUsable())
        return;

    auto& band = settings.bands[(size_t) dragged.band];
    const auto set = [] (PreviewHandle& h, float v) { h.setValue (juce::jlimit (h.minimum, h.maximum, v)); };
    const auto moved = e.position - dragFrom;

    if (dragged.isEdge())
        set (band.q, (float) eqBandQ (band.frequency.value(), unboundedHz (startEdgeX + moved.x), rate(),
                                      dragged.part == Part::highEdge, band.q.maximum));
    else
    {
        set (band.frequency, (float) unboundedHz (startX + moved.x));
        // On the curve's scale wherever it is held, so the handle moves as
        // far as the pointer does.
        set (band.gain, startGain - moved.y / (plotArea().getHeight() * 0.5f) * gainRangeDb);
    }

    // At once, not at the next tick: the picture follows the hand.
    refresh();
}

void EqualiserGraph::mouseUp (const juce::MouseEvent& e)
{
    endDrag();
    // A lifted finger is over nothing.
    hovered = e.source.isTouch() ? Grab {} : grabAt (e.position);
    repaint();
}

void EqualiserGraph::hover (Grab now)
{
    if (now == hovered)
        return;
    hovered = now;
    setMouseCursor (now.isEdge() ? juce::MouseCursor::LeftRightResizeCursor
                    : now        ? juce::MouseCursor::DraggingHandCursor
                                 : juce::MouseCursor::NormalCursor);
    repaint();
}

void EqualiserGraph::mouseMove (const juce::MouseEvent& e)
{
    hover (grabAt (e.position));
}

void EqualiserGraph::mouseExit (const juce::MouseEvent&)
{
    hover ({});
}

void EqualiserGraph::mouseDoubleClick (const juce::MouseEvent& e)
{
    // Flat, which is the one gain nobody wants to hunt for with a mouse.
    const auto grab = dragged ? dragged : grabAt (e.position);
    if (! grab || ! isUsable())
        return;

    // Let go first: the press that made this a double-click began a drag,
    // which would go on from the gain it found.
    endDrag();
    auto& gain = settings.bands[(size_t) grab.band].gain;
    if (gain.beginGesture != nullptr)
        gain.beginGesture();
    gain.setValue (0.0f);
    if (gain.endGesture != nullptr)
        gain.endGesture();
    refresh();
}

void EqualiserGraph::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    const auto grab = dragged ? dragged : grabAt (e.position);
    if (! grab || ! isUsable())
        return;

    auto& q = settings.bands[(size_t) grab.band].q;
    q.setValue (juce::jlimit (q.minimum, q.maximum, q.value() * (1.0f + wheel.deltaY * 1.5f)));
    refresh();
}

} // namespace carve::app
