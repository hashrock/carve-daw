#include "SongOverlays.h"
#include "TextFonts.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>
#include <utility>

namespace carve::visual::overlay
{

namespace
{
    using Look = model::VisualLook;
    static_assert (Look::defaultWeight == usualTextWeight);

    const juce::Colour pink { 0xffff7eb6 }, orange { 0xffffa066 }, yellow { 0xffffd866 }, green { 0xff8ee89a },
                       cyan { 0xff6fdcf2 }, violet { 0xffb79bff };

    // How much of the frame's width what goes by fades in and out over.
    constexpr float edgeFade = 0.08f;

    // Where "now" is across a roll: left of the middle, so more is seen of
    // what is coming than of what has been.
    constexpr float nowAcross = 0.34f;

    juce::Colour colourFor (Look::Tint tint, juce::Colour automatic)
    {
        switch (tint)
        {
            case Look::Tint::automatic:  return automatic;
            case Look::Tint::white:      return juce::Colours::white;
            case Look::Tint::pink:       return pink;
            case Look::Tint::orange:     return orange;
            case Look::Tint::yellow:     return yellow;
            case Look::Tint::green:      return green;
            case Look::Tint::cyan:       return cyan;
            case Look::Tint::violet:     return violet;
        }

        return automatic;
    }

    juce::Colour partColour (int index)
    {
        const juce::Colour colours[] { pink, cyan, yellow, violet, green, orange };
        return colours[(size_t) index % std::size (colours)];
    }

    juce::Colour shade (float alpha)  { return juce::Colours::black.withAlpha (alpha); }

    juce::ColourGradient fadedAtEdges (juce::Colour colour, float width)
    {
        const auto clear = colour.withAlpha (0.0f);
        juce::ColourGradient gradient (clear, 0.0f, 0.0f, clear, width, 0.0f, false);
        gradient.addColour (edgeFade, colour);
        gradient.addColour (1.0 - edgeFade, colour);
        return gradient;
    }

    // The same, for what is filled in one piece.
    float fadeAt (float x, float width)
    {
        return juce::jlimit (0.0f, 1.0f, juce::jmin (x, width - x) / (edgeFade * width));
    }

    juce::AffineTransform placeWords (juce::Point<float> at, float height)
    {
        return juce::AffineTransform::scale (height / wordHeight).translated (at);
    }

    // The dark edge of words `height` tall, 0..1. Up to the default it only
    // darkens, as wide on any words; over it it widens too, by their height,
    // as a caption's does. The width is the frame's own pixels: a path is
    // moved and scaled before it is stroked.
    struct Edge
    {
        Edge (float strength, float height)
            : alpha (juce::jmin (1.0f, strength <= Look::defaultOutline ? 1.1f * strength : 0.55f + 1.8f * (strength - Look::defaultOutline))),
              width (11.0f + 0.4f * height * juce::jmax (0.0f, strength - Look::defaultOutline))
        {
        }

        void draw (juce::Graphics& g, const juce::Path& path, const juce::AffineTransform& transform, float opacity, float scale = 1.0f) const
        {
            if (alpha <= 0.0f)
                return;

            g.setColour (shade (alpha * opacity));
            g.strokePath (path, juce::PathStrokeType (width * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), transform);
        }

        float alpha, width;
    };

    // Words with their left end and baseline at `at`, `height` tall.
    void fillWords (juce::Graphics& g, const juce::Path& path, juce::Point<float> at, float height, juce::Colour colour)
    {
        const auto transform = placeWords (at, height);
        Edge (Look::defaultOutline, height).draw (g, path, transform, colour.getFloatAlpha());
        g.setColour (colour);
        g.fillPath (path, transform);
    }

    // What words and their edge cast, down to the right. It is blurred small
    // and drawn up to size, which a blur does not show: at the size of a
    // video's title it would take longer than the rest of the frame.
    void castShadow (juce::Graphics& g, const juce::Path& path, juce::Point<float> at, float height, float outline, float strength)
    {
        constexpr float castHeight = 32.0f;
        constexpr int blur = 5, offset = 2, margin = 2 * blur;
        const Edge edge (outline, height);
        const auto scale = castHeight / wordHeight, edgeScale = castHeight / height;
        const auto area = (path.getBounds() * scale).expanded (edge.width * edgeScale * 0.5f).getSmallestIntegerContainer().expanded (margin);
        juce::Image cast (juce::Image::ARGB, area.getWidth(), area.getHeight(), true, juce::SoftwareImageType());
        {
            juce::Graphics inside (cast);
            const auto transform = juce::AffineTransform::scale (scale).translated (-area.getPosition().toFloat());
            edge.draw (inside, path, transform, 1.0f, edgeScale);
            inside.setColour (juce::Colours::black);
            inside.fillPath (path, transform);
        }

        const juce::Graphics::ScopedSaveState saved (g);
        g.addTransform (juce::AffineTransform::translation (area.getPosition().toFloat()).scaled (height / castHeight).translated (at));

        // Twice in the upper half: a blur leaves a thin stroke's shadow faint
        // however dark it is drawn.
        for (const auto alpha : { juce::jmin (1.0f, 2.0f * strength), 2.0f * strength - 1.0f })
            if (alpha > 0.0f)
                juce::DropShadow (shade (alpha), blur, { offset, offset }).drawForImage (g, cast);
    }

    // Song beats and MIDI pitches to the frame's pixels.
    struct RollView
    {
        float width = 0.0f, nowX = 0.0f, pixelsPerBeat = 0.0f, rowHeight = 0.0f, centreY = 0.0f;
        double now = 0.0, centrePitch = 60.0;

        float xOf (double beat) const   { return nowX + (float) ((beat - now) * pixelsPerBeat); }
        float yOf (double pitch) const  { return centreY - (float) (pitch - centrePitch) * rowHeight; }
        double beatAt (float x) const   { return now + (x - nowX) / pixelsPerBeat; }
        double firstBeat() const        { return beatAt (0.0f); }
        double lastBeat() const         { return beatAt (width); }
    };

    void drawNotes (juce::Graphics& g, const RollView& view, const model::VisualPart& part, juce::Colour colour, float strength)
    {
        const auto first = view.firstBeat(), last = view.lastBeat();
        const auto height = juce::jmax (3.0f, view.rowHeight * 0.84f);

        for (const auto& note : part.notes)
        {
            if (note.start > last)
                break;

            if (note.end < first)
                continue;

            // Lit from its start to its end, and out over a moment after.
            const auto lit = view.now < note.start ? 0.0f
                           : view.now < note.end   ? 1.0f
                                                   : juce::jmax (0.0f, 1.0f - (float) (view.now - note.end) / 0.35f);
            const auto struck = lit > 0.0f ? (float) std::exp (-(view.now - note.start) * 5.0) : 0.0f;
            const auto alpha = (view.now < note.start ? 0.85f : 0.45f) * (0.6f + 0.4f * note.level) * strength;

            const auto x0 = view.xOf (note.start), x1 = view.xOf (note.end);
            const auto gap = juce::jmin (2.0f, (x1 - x0) * 0.2f);
            const auto box = juce::Rectangle<float> (x0, view.yOf (note.pitch) - height * 0.5f, juce::jmax (3.0f, x1 - x0 - gap), height)
                                 .expanded (2.0f * struck);
            const auto corner = juce::jmin (box.getHeight() * 0.5f, 9.0f);

            // A glow, a few widening coats of itself.
            for (int coat = 4; lit > 0.0f && coat > 0; --coat)
            {
                const auto reach = (float) coat * (2.0f + height * 0.1f);
                g.setGradientFill (fadedAtEdges (colour.withAlpha (lit * (0.1f + 0.08f * struck)), view.width));
                g.fillRoundedRectangle (box.expanded (reach), corner + reach);
            }

            g.setGradientFill (fadedAtEdges (shade (0.3f * juce::jmax (alpha, lit)), view.width));
            g.drawRoundedRectangle (box.expanded (0.75f), corner, 1.5f);
            g.setGradientFill (fadedAtEdges (colour.interpolatedWith (juce::Colours::white, lit * 0.55f)
                                                 .withAlpha (alpha + (1.0f - alpha) * lit * strength), view.width));
            g.fillRoundedRectangle (box, corner);
        }
    }

    // Every stretch of the sung line in view, as PianoRollComponent's paintSungPitch draws it.
    juce::Path sungPath (const RollView& view, const model::VisualPart& part, std::optional<juce::Point<float>>& now)
    {
        juce::Path path;
        const auto first = view.firstBeat(), last = view.lastBeat();
        const auto step = 2.0 / view.pixelsPerBeat;

        for (const auto& line : part.lines)
        {
            // The first note can reach back over the start of its repeat.
            if (line.origin - 1.0 > last || line.origin + line.length < first)
                continue;

            for (const auto& segment : line.segments)
            {
                if (line.origin + segment.from > last || line.origin + segment.to < first)
                    continue;

                for (const auto& piece : model::singing::outsideSpans (segment.from, segment.to, line.gaps))
                {
                    const auto from = juce::jmax (piece.start, first - line.origin), to = juce::jmin (piece.end, last - line.origin);

                    if (to <= from)
                        continue;

                    const auto pointAt = [&] (double beat) { return juce::Point<float> (view.xOf (line.origin + beat), view.yOf (line.pitchAt (segment, beat))); };
                    path.startNewSubPath (pointAt (from));

                    for (auto beat = from + step; beat < to; beat += step)
                        path.lineTo (pointAt (beat));

                    path.lineTo (pointAt (to));

                    if (const auto at = view.now - line.origin; at >= from && at < to)
                        now = pointAt (at);
                }
            }
        }

        return path;
    }

    void drawSungLine (juce::Graphics& g, const RollView& view, const model::VisualPart& part)
    {
        std::optional<juce::Point<float>> now;
        const auto path = sungPath (view, part, now);
        const auto thickness = juce::jlimit (2.5f, 5.0f, view.rowHeight * 0.12f);

        const auto stroke = [&] (juce::Colour colour, float width)
        {
            g.setGradientFill (fadedAtEdges (colour, view.width));
            g.strokePath (path, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        };
        stroke (shade (0.5f), thickness + 4.0f);
        stroke (juce::Colours::white, thickness);

        if (now)
            for (const auto& [radius, colour] : { std::pair { 5.0f, juce::Colours::white.withAlpha (0.25f) },
                                                  std::pair { 3.4f, shade (0.5f) }, std::pair { 2.5f, juce::Colours::white } })
            {
                g.setColour (colour);
                g.fillEllipse (juce::Rectangle<float> (thickness * radius, thickness * radius).withCentre (*now));
            }
    }

    void drawLyrics (juce::Graphics& g, const RollView& view, const VisualScene& scene, const model::VisualPart& part)
    {
        const auto height = juce::jlimit (20.0f, 44.0f, view.rowHeight * 0.95f);
        int before = 0;

        for (const auto& note : part.notes)
        {
            if (note.start > view.lastBeat())
                break;

            // On the side the sung line does not come in from: over a note
            // risen to, under one fallen to.
            const bool over = std::exchange (before, note.pitch) <= note.pitch;

            const auto x = view.xOf (note.start);
            const auto words = scene.words.find ({ {}, Look::defaultWeight, note.lyric });

            if (x < 0.0f || words == scene.words.end())
                continue;

            const bool singing = view.now >= note.start && view.now < note.end;
            const auto alpha = fadeAt (x, view.width) * (singing || view.now < note.start ? 1.0f : 0.6f);
            fillWords (g, *words->second, { x + 2.0f, view.yOf (note.pitch) + (over ? view.rowHeight * -0.5f - height * 0.25f : view.rowHeight * 0.5f + height * 0.95f) }, height,
                       juce::Colours::white.withAlpha (alpha));
        }
    }
}

std::shared_ptr<const juce::Path> pathForWords (const juce::String& words, const juce::String& font, int weight)
{
    static std::mutex lock;
    static std::map<VisualScene::WordsKey, std::shared_ptr<const juce::Path>> made;

    // By the font it comes out in, so that one missing is looked for again
    // once it has been installed.
    const VisualScene::WordsKey key (hasTextFont (font) ? font : juce::String(), weight, words);
    const std::scoped_lock held (lock);

    if (const auto found = made.find (key); found != made.end())
        return found->second;

    // Text being typed leaves a path for every letter on the way.
    if (made.size() > 4000)
        made.clear();

    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText (makeTextFont (std::get<0> (key), weight, wordHeight), words, 0.0f, 0.0f);
    auto path = std::make_shared<juce::Path>();
    glyphs.createPath (*path);
    made[key] = path;
    return path;
}

void drawPianoRoll (juce::Graphics& g, const VisualScene& scene, const model::VisualHit& hit, double beat)
{
    const auto source = scene.findPart (hit.look.getSourceId());
    std::vector<const model::VisualPart*> shown;

    if (source != nullptr)
        shown.push_back (source);
    else
        for (const auto& part : scene.parts)
            if (part.heard)
                shown.push_back (&part);

    // The pitches anywhere in the clip, so the roll stands still while it
    // goes by.
    int lowest = 128, highest = -1;

    for (const auto* part : shown)
        for (const auto& note : part->notes)
            if (note.end > hit.startBeat && note.start < hit.endBeat)
            {
                lowest = juce::jmin (lowest, note.pitch);
                highest = juce::jmax (highest, note.pitch);
            }

    if (highest < lowest)
        return;

    const auto width = (float) scene.size.width, height = (float) scene.size.height;
    const bool upright = height > width;
    const auto place = hit.look.getPlace (model::VisualContent::pianoRoll, scene.getShape());
    const auto across = hit.look.getBeats() > 0 ? hit.look.getBeats() : (upright ? 4 : 8) * (source != nullptr ? 1 : 2);

    // One part alone is drawn large, but a tune of three notes not as slabs.
    const auto bandHeight = place.size * height;
    RollView view;
    view.width = width;
    view.nowX = width * nowAcross;
    view.pixelsPerBeat = width / (float) across;
    view.rowHeight = juce::jmin (bandHeight / (float) (highest - lowest + 3), juce::jmax (width, height) * 0.04f);
    view.centreY = place.position * height;
    view.now = beat;
    view.centrePitch = (lowest + highest) * 0.5;

    {
        const auto top = view.centreY - bandHeight * 0.5f, bottom = view.centreY + bandHeight * 0.5f;
        const auto clear = juce::Colours::white.withAlpha (0.0f);
        juce::ColourGradient line (clear, 0.0f, top, clear, 0.0f, bottom, false);
        line.addColour (0.2, juce::Colours::white.withAlpha (0.6f));
        line.addColour (0.8, juce::Colours::white.withAlpha (0.6f));
        g.setGradientFill (line);
        g.fillRect (juce::Rectangle<float> (view.nowX - 1.0f, top, 2.0f, bandHeight));
    }

    for (const auto* part : shown)
    {
        const bool sung = source != nullptr && ! part->lines.empty();

        // Under a sung line, which is what is there to be looked at.
        drawNotes (g, view, *part, colourFor (hit.look.getTint(), partColour (part->index)), sung ? 0.7f : 1.0f);

        if (sung)
            drawSungLine (g, view, *part);
    }

    if (source != nullptr && hit.look.showsLyrics())
        drawLyrics (g, view, scene, *source);
}

void drawSpectrum (juce::Graphics& g, const VisualScene& scene, const Look& look, const SpectrumLevels& levels)
{
    const auto width = (float) scene.size.width, height = (float) scene.size.height;
    const auto place = look.getPlace (model::VisualContent::spectrum, scene.getShape());
    const auto area = juce::Rectangle<float> (width * 0.88f, place.size * height).withCentre ({ width * 0.5f, place.position * height });
    const auto style = look.getStyle();

    // Fewer, wider bars where the frame is narrow.
    const int perBar = width < height ? 2 : 1;
    const int bars = spectrumBands / perBar;
    const auto levelOf = [&] (int bar)
    {
        float level = 0.0f;

        for (int i = 0; i < perBar; ++i)
            level = juce::jmax (level, levels[(size_t) (bar * perBar + i)]);

        return level;
    };

    const auto fill = [&]
    {
        if (look.getTint() != Look::Tint::automatic)
            return juce::ColourGradient (colourFor (look.getTint(), {}), area.getX(), 0.0f,
                                         colourFor (look.getTint(), {}), area.getRight(), 0.0f, false);

        juce::ColourGradient spread (pink, area.getX(), 0.0f, cyan, area.getRight(), 0.0f, false);
        spread.addColour (0.5, violet);
        return spread;
    }();

    if (style == Look::Style::line)
    {
        juce::Path line;
        const auto pointAt = [&] (int bar)
        {
            const auto b = juce::jlimit (0, bars - 1, bar);
            return juce::Point<float> (area.getX() + area.getWidth() * (float) b / (float) (bars - 1),
                                       area.getBottom() - area.getHeight() * levelOf (b));
        };

        // Curved through the points between each two bands.
        line.startNewSubPath (pointAt (0));

        for (int bar = 1; bar < bars; ++bar)
            line.quadraticTo (pointAt (bar), (pointAt (bar) + pointAt (bar + 1)) * 0.5f);

        auto under = line;
        under.lineTo (area.getBottomRight());
        under.lineTo (area.getBottomLeft());
        under.closeSubPath();

        auto faint = fill;
        faint.multiplyOpacity (0.35f);
        g.setGradientFill (faint);
        g.fillPath (under);

        g.setColour (shade (0.4f));
        g.strokePath (line, juce::PathStrokeType (7.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setGradientFill (fill);
        g.strokePath (line, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }

    const auto pitch = area.getWidth() / (float) bars;
    const auto barWidth = pitch * 0.62f;
    juce::Path shapes, edges;

    for (int bar = 0; bar < bars; ++bar)
    {
        // Never less than a dot: silence is a row of them, so the clip can be
        // placed while nothing plays.
        const auto tall = juce::jmax (barWidth, area.getHeight() * levelOf (bar));
        const auto x = area.getX() + pitch * ((float) bar + 0.5f) - barWidth * 0.5f;
        const auto y = style == Look::Style::mirror ? area.getCentreY() - tall * 0.5f : area.getBottom() - tall;
        const juce::Rectangle<float> box (x, y, barWidth, tall);
        shapes.addRoundedRectangle (box, barWidth * 0.5f);
        edges.addRoundedRectangle (box.expanded (1.5f), barWidth * 0.5f + 1.5f);
    }

    g.setColour (shade (0.35f));
    g.fillPath (edges);
    g.setGradientFill (fill);
    g.fillPath (shapes);
}

namespace
{
    struct TextLine
    {
        const juce::Path* path;
        juce::Point<float> origin;   // of its baseline
        float size;                  // the font's height
    };

    std::vector<TextLine> layOutText (const VisualScene& scene, const Look& look)
    {
        const auto width = (float) scene.size.width, height = (float) scene.size.height;
        const auto place = look.getPlace (model::VisualContent::text, scene.getShape());
        const auto lines = juce::StringArray::fromLines (look.getText());
        const auto margin = width * 0.05f;

        std::vector<const juce::Path*> paths;
        auto size = place.size * height;

        // All of it smaller, rather than a long line off the frame's sides.
        for (const auto& line : lines)
        {
            const auto found = scene.words.find ({ look.getFont(), look.getWeight(), line });
            paths.push_back (found != scene.words.end() ? found->second.get() : nullptr);

            if (paths.back() != nullptr && ! paths.back()->isEmpty())
                size = juce::jmin (size, (width - 2.0f * margin) * wordHeight / paths.back()->getBounds().getWidth());
        }

        const auto spacing = size * 1.2f;
        const auto moved = (look.getAcross() - 0.5f) * width;
        auto baseline = place.position * height - spacing * (float) (lines.size() - 1) * 0.5f + size * 0.35f;
        std::vector<TextLine> laidOut;

        for (const auto* path : paths)
        {
            if (path != nullptr && ! path->isEmpty())
            {
                const auto bounds = path->getBounds();
                const auto drawn = bounds.getWidth() * size / wordHeight;
                const auto left = look.getAlign() == Look::Align::left    ? margin
                                : look.getAlign() == Look::Align::right   ? width - margin - drawn
                                                                          : (width - drawn) * 0.5f;
                laidOut.push_back ({ path, { left + moved - bounds.getX() * size / wordHeight, baseline }, size });
            }

            baseline += spacing;
        }

        return laidOut;
    }
}

void drawText (juce::Graphics& g, const VisualScene& scene, const Look& look)
{
    const auto lines = layOutText (scene, look);

    // All of each before the next, or a line's edge and shadow lie over the
    // words of the one above it.
    if (const auto shadow = look.getShadow(); shadow > 0.0f)
        for (const auto& line : lines)
            castShadow (g, *line.path, line.origin, line.size, look.getOutline(), shadow);

    for (const auto& line : lines)
        Edge (look.getOutline(), line.size).draw (g, *line.path, placeWords (line.origin, line.size), 1.0f);

    g.setColour (colourFor (look.getTint(), juce::Colours::white));

    for (const auto& line : lines)
        g.fillPath (*line.path, placeWords (line.origin, line.size));
}

juce::Rectangle<float> getTextBounds (const VisualScene& scene, const Look& look)
{
    juce::Rectangle<float> all;

    for (const auto& line : layOutText (scene, look))
    {
        const auto bounds = line.path->getBounds() * (line.size / wordHeight) + line.origin;
        all = all.isEmpty() ? bounds : all.getUnion (bounds);
    }

    return all;
}

} // namespace carve::visual::overlay
