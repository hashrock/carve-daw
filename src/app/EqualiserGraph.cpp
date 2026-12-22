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

    // The least the handle for how far a band ducks hangs under the band's.
    constexpr float minimumRangeOffset = isTouchUi ? 40.0f : 22.0f;
    constexpr float duckSwitchWidth = isTouchUi ? 44.0f : 34.0f, duckSwitchHeight = isTouchUi ? 24.0f : 16.0f;
    constexpr float duckSwitchGrab = isTouchUi ? 10.0f : 2.0f;

    const juce::Colour background { 0xff1c1c20 };
    const juce::Colour grid { 0xff32323a };
    const juce::Colour gridZero { 0xff4a4a54 };
    const juce::Colour curveColour { 0xffe0a24f };
    const juce::Colour duckColour { 0xffe0706a };   // what is taken off, as a gain reduction's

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

void EqualiserGraph::showSpectrogram (bool shouldShow)
{
    showsSpectrogram = shouldShow;
    hovered = dragged = {};
    refresh();
}

void EqualiserGraph::setWorking (bool now)
{
    if (now == working)
        return;
    working = now;
    if (working)
        refresh();
}

void EqualiserGraph::matchTracks()
{
    if (settings.feed == nullptr || ! settings.feed->canHaveSidechain())
        return;

    auto& feed = *settings.feed;
    const auto ducking = anyDucks();
    const auto beside = feed.getOverlay(), heard = feed.getSidechainSource();
    if (ducking && beside != heard)
    {
        // Picked by the user since, or a band just switched on with a track
        // there and none heard: that is the one. Otherwise the song has it
        // (an undo, a window opened on a band that ducks).
        const auto picked = matchedDucking == true && beside != matchedOverlay;
        const auto switchedOn = matchedDucking == false && heard.isEmpty() && beside.isNotEmpty();
        if (! ((picked || switchedOn) && feed.setSidechainSource (beside, picked)))
            feed.setOverlay (heard);
    }
    matchedDucking = ducking;
    matchedOverlay = feed.getOverlay();
}

void EqualiserGraph::refresh()
{
    if (isUsable())
        matchTracks();
    if (working && shownSpectrogram() != nullptr && settings.values != nullptr)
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
    if (shownSpectrogram() != nullptr)
        area = area.withHeight (area.getHeight() * (float) curveHeight / (float) preferredHeight);
    return area.reduced (8.0f, 6.0f).withTrimmedBottom (16.0f);
}

juce::Rectangle<float> EqualiserGraph::spectrogramArea() const
{
    if (shownSpectrogram() == nullptr)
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

bool EqualiserGraph::ducks (int band) const
{
    const auto& duck = settings.bands[(size_t) band].duck;
    return duck && duck.value() >= 0.5f;
}

bool EqualiserGraph::anyDucks() const
{
    for (int i = 0; i < (int) settings.bands.size(); ++i)
        if (ducks (i))
            return true;
    return false;
}

juce::Point<float> EqualiserGraph::rangePosition (int band) const
{
    // Never so near the band's own handle that only that can be taken.
    const auto& b = settings.bands[(size_t) band];
    const auto handle = handlePosition (band);
    const auto y = std::max (gainToY (b.gain.value() + b.range.value()), handle.y + minimumRangeOffset);
    return { handle.x, std::min (y, std::max (handle.y + handleRadius, plotArea().getBottom() - 4.0f)) };
}

juce::Rectangle<float> EqualiserGraph::duckSwitchArea (int band) const
{
    return juce::Rectangle<float> (duckSwitchWidth, duckSwitchHeight)
        .withCentre ({ frequencyToX (settings.bands[(size_t) band].frequency.value()),
                       spectrogramArea().getY() + 22.0f + duckSwitchHeight * 0.5f });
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
        for (int i = 0; i < (int) settings.bands.size(); ++i)
            if (ducks (i))
                if (const auto distance = rangePosition (i).getDistanceFrom (position); distance < closestDistance)
                {
                    closest = { i, Part::range };
                    closestDistance = distance;
                }
        return closest;
    }

    // The switches first: they lie on the strips. Of two that overlap, the
    // nearer.
    Grab pressed;
    auto pressedDistance = std::numeric_limits<float>::max();
    for (int i = 0; i < (int) settings.bands.size(); ++i)
        if (const auto area = duckSwitchArea (i); settings.bands[(size_t) i].duck && area.expanded (duckSwitchGrab).contains (position))
            if (const auto distance = area.getCentre().getDistanceFrom (position); distance < pressedDistance)
            {
                pressed = { i, Part::duckSwitch };
                pressedDistance = distance;
            }
    if (pressed)
        return pressed;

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

    if (shownSpectrogram() != nullptr)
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

    // With the bands that duck down to where the playhead has them, and to
    // the most they are down here, drawn under it.
    std::array<float, 4> now {}, deepest {};
    auto anyDown = false;
    if (shownSpectrogram() != nullptr)
        for (int i = 0; i < (int) now.size(); ++i)
        {
            now[(size_t) i] = spectrogram->duckingNow (i);
            deepest[(size_t) i] = spectrogram->deepestDucking (i);
            anyDown = anyDown || deepest[(size_t) i] > 0.05f;
        }

    // A point a pixel, from carve-core's port where the build has it (the
    // code the sound runs), else from the C++ kernel's own design.
    std::vector<float> xs, ys;
    for (float x = area.getX(); x <= area.getRight(); x += 1.0f)
        xs.push_back ((float) unboundedHz (x));

    ys.resize (xs.size());

    if (! kernels::portGraph (Kernel::info.xmlTypeName, "response", values, sampleRate, xs, ys))
        for (size_t i = 0; i < xs.size(); ++i)
            ys[i] = Kernel::responseDb (values, sampleRate, xs[i]);

    const auto pathOf = [&] (const std::array<float, 4>& down)
    {
        juce::Path line;
        for (size_t i = 0; i < xs.size(); ++i)
        {
            auto db = ys[i];
            for (int band = 0; band < (int) down.size(); ++band)
                if (down[(size_t) band] > 0.0f)
                    db += Kernel::duckResponseDb (values, band, -down[(size_t) band], sampleRate, xs[i]);
            const juce::Point<float> p { area.getX() + (float) i, gainToY (db) };
            if (i == 0)
                line.startNewSubPath (p);
            else
                line.lineTo (p);
        }
        return line;
    };

    const auto path = pathOf (now);
    if (anyDown)
    {
        // From where it rests to the deepest, the stretch it moves over.
        const auto resting = pathOf ({}), lowest = pathOf (deepest);
        auto over = resting;
        for (auto i = xs.size(); i-- > 0;)
        {
            auto db = ys[i];
            for (int band = 0; band < (int) deepest.size(); ++band)
                db += Kernel::duckResponseDb (values, band, -deepest[(size_t) band], sampleRate, xs[i]);
            over.lineTo (area.getX() + (float) i, gainToY (db));
        }
        over.closeSubPath();
        g.setColour (duckColour.withAlpha (0.22f));
        g.fillPath (over);
        g.setColour (duckColour.withAlpha (0.8f));
        const float dashes[] { 4.0f, 3.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.2f).createDashedStroke (dashed, lowest, dashes, 2);
        g.fillPath (dashed);
        g.setColour (curveColour.withAlpha (0.4f));
        g.strokePath (resting, juce::PathStrokeType (1.0f));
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
        if (ducks (i))
        {
            // Hung from the band's handle: an arrowhead at how far down.
            const auto low = rangePosition (i);
            const auto held = i == shown.band && shown.part == Part::range;
            g.setColour (bandColours[i].withAlpha (0.6f));
            g.drawLine ({ at.translated (0.0f, handleRadius), low }, 1.2f);
            juce::Path arrow;
            const auto size = held ? 8.0f : 6.5f;
            arrow.addTriangle (low.x - size, low.y - size * 0.7f, low.x + size, low.y - size * 0.7f, low.x, low.y + size * 0.7f);
            g.setColour (background);
            g.strokePath (arrow, juce::PathStrokeType (4.0f));
            g.setColour (held ? bandColours[i].brighter (0.5f) : bandColours[i]);
            g.fillPath (arrow);
        }
        paintNumber (g, i, at, 1.0f);
    }
}

void EqualiserGraph::paintDuckSwitch (juce::Graphics& g, int band, bool held)
{
    if (! settings.bands[(size_t) band].duck)
        return;

    const auto area = duckSwitchArea (band);
    const auto on = ducks (band);
    const auto colour = bandColours[band];
    g.setColour (on ? colour : background.withAlpha (0.85f));
    g.fillRoundedRectangle (area, area.getHeight() * 0.5f);
    g.setColour (colour.withAlpha (on ? 1.0f : held ? 1.0f : 0.6f));
    g.drawRoundedRectangle (area.reduced (0.5f), area.getHeight() * 0.5f, held ? 1.6f : 1.0f);
    g.setColour (on ? background : colour.withAlpha (held ? 1.0f : 0.8f));
    g.setFont (uiFont (fonts::small, juce::Font::bold));
    g.drawText (TRANS ("Duck"), area, juce::Justification::centred, false);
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

        // When it ducks, and how far: in from both sides, as the rows go down.
        if (const auto down = spectrogram->duckingOf (i); ducks (i) && ! down.empty())
        {
            const auto range = std::max (1.0f, -settings.bands[(size_t) i].range.value());
            const auto rowHeight = panel.getHeight() / (float) down.size();
            const auto halfWidth = std::min (on ? 22.0f : 14.0f, 0.5f * strip.getWidth());
            juce::Path shape;
            shape.startNewSubPath (s.centre, panel.getY());
            for (size_t f = 0; f < down.size(); ++f)
                shape.lineTo (s.centre + halfWidth * std::min (1.0f, down[f] / range), panel.getY() + rowHeight * ((float) f + 0.5f));
            shape.lineTo (s.centre, panel.getBottom());
            for (size_t f = down.size(); f-- > 0;)
                shape.lineTo (s.centre - halfWidth * std::min (1.0f, down[f] / range), panel.getY() + rowHeight * ((float) f + 0.5f));
            shape.closeSubPath();
            g.setColour (duckColour.withAlpha (on ? 0.22f : 0.14f));
            g.fillPath (shape);
            g.setColour (duckColour.withAlpha (on ? 1.0f : 0.8f));
            g.strokePath (shape, juce::PathStrokeType (1.4f));
        }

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
        paintDuckSwitch (g, i, on && shown.part == Part::duckSwitch);
    };

    for (int i = 0; i < (int) settings.bands.size(); ++i)
        if (i != shown.band)
            paintStrip (i, false);
    if (shown)
        paintStrip (shown.band, true);

    // Ducking, with nothing to duck under.
    if (anyDucks() && ! spectrogram->hasSidechain())
    {
        g.setFont (uiFont (fonts::small));
        const auto words = settings.feed != nullptr && settings.feed->canHaveSidechain()
                               ? TRANS ("Pick the track to duck under in Overlay")
                               : TRANS ("Duck works on a track, not on a group, a return or the master");
        const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), words) + 14.0f;
        const auto box = juce::Rectangle<float> (width, 18.0f).withCentre ({ panel.getCentreX(), panel.getBottom() - 14.0f });
        g.setColour (background.withAlpha (0.88f));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (juce::Colour (0xffd8d8dc));
        g.drawText (words, box, juce::Justification::centred);
    }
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
                           + band.gain.valueText() + "   Q " + band.q.valueText()
                           + (ducks (shown.band) ? "   Duck " + band.range.valueText() : juce::String());

    g.setFont (uiFont (fonts::normal, juce::Font::bold));
    const auto width = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), description) + 16.0f;
    const auto onStrip = shown.part != Part::handle && shown.part != Part::range && shownSpectrogram() != nullptr;
    const auto within = onStrip ? spectrogramArea() : plotArea();
    auto box = juce::Rectangle<float> (width, 20.0f).withPosition (within.getX() + 4.0f, within.getY() + 2.0f);
    if (onStrip)
        box = box.withCentre ({ stripFor (shown.band).centre, within.getY() + 22.0f + duckSwitchHeight + 14.0f });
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
    if (grab.part == Part::range)
        begin (band.range);
    else if (grab.isEdge())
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
    if (dragged.part == Part::range)
        end (band.range);
    else if (dragged.isEdge())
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

    if (grab.part == Part::duckSwitch)
    {
        auto& duck = settings.bands[(size_t) grab.band].duck;
        if (duck.beginGesture != nullptr)
            duck.beginGesture();
        const auto first = ! anyDucks();
        duck.setValue (ducks (grab.band) ? 0.0f : 1.0f);
        if (duck.endGesture != nullptr)
            duck.endGesture();
        // The first to duck does so under the track beside it, in the one
        // undo step with the switch.
        if (first && settings.feed != nullptr && settings.feed->getOverlay().isNotEmpty()
            && settings.feed->getOverlay() != settings.feed->getSidechainSource())
            settings.feed->setSidechainSource (settings.feed->getOverlay(), false);
        refresh();
        return;
    }

    const auto& band = settings.bands[(size_t) grab.band];
    const auto hz = band.frequency.value();
    dragFrom = e.position;
    if (grab.part == Part::range)
        startRange = band.range.value();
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

    if (dragged.part == Part::range)
        set (band.range, startRange - moved.y / (plotArea().getHeight() * 0.5f) * gainRangeDb);
    else if (dragged.isEdge())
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
                    : now.part == Part::duckSwitch ? juce::MouseCursor::PointingHandCursor
                    : now.part == Part::range      ? juce::MouseCursor::UpDownResizeCursor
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
    if (! grab || ! isUsable() || grab.part == Part::duckSwitch)
        return;

    // Let go first: the press that made this a double-click began a drag,
    // which would go on from the gain it found.
    endDrag();
    if (grab.part == Part::range)
    {
        auto& range = settings.bands[(size_t) grab.band].range;
        if (const auto usual = range.defaultValue != nullptr ? range.defaultValue() : std::nullopt)
        {
            if (range.beginGesture != nullptr)
                range.beginGesture();
            range.setValue (*usual);
            if (range.endGesture != nullptr)
                range.endGesture();
        }
        refresh();
        return;
    }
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
