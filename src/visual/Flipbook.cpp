#include "Flipbook.h"

#include "base/FileWrite.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace carve::visual
{

namespace
{
    constexpr int numPixels = Flipbook::numPixels;

    // Five rows of four: the neutrals, then warm to cool, then the in-betweens
    // a face, a sky and a shadow want. A new flipbook's; each one keeps its
    // own, changed as the user likes.
    const std::array<juce::uint32, Flipbook::numDefaultColours> defaultPalette
    {
        0xff1a1a1e, 0xff5a5a62, 0xffa8a8b0, 0xffffffff,
        0xffe5383b, 0xfff2862e, 0xfff6d32d, 0xff8fd14f,
        0xff2e9e57, 0xff1fb5a8, 0xff4fb3f0, 0xff2f5ed8,
        0xff4b3aa8, 0xff8e44c8, 0xfff27ab8, 0xff8a5a3b,
        0xffc99a6b, 0xfff6c9a8, 0xfff3e7c9, 0xff1f2a5a,
    };

    // Before the paper had a colour of its own it was this index of the
    // (then fixed) palette, white unless told otherwise.
    constexpr std::uint8_t legacyWhite = 4;

    // The dot screen: a 12x12 tile holding two dots, each pixel's number
    // the count painted before it. A tone of n% paints the pixels numbered
    // below n% of the tile, so a darker tone paints all a lighter one does
    // and both dots grow alike. Made by scripts/flipbook-tone-previews.py
    // (dot_rank): a cos+cos spot function, ties ordered round the dot.
    constexpr int screenSize = 12;
    constexpr std::uint8_t dotScreen[screenSize][screenSize]
    {
        {   2,  16,  40, 104, 128, 140, 142, 122,  98,  34,  10,   0 },
        {  14,  26,  56,  88, 116, 134, 132, 118,  82,  50,  24,  12 },
        {  38,  54,  66,  76,  94, 110, 108,  92,  78,  64,  52,  36 },
        { 102,  86,  75,  70,  62,  46,  44,  60,  68,  77,  84, 100 },
        { 126, 115,  80,  48,  30,  22,  20,  28,  58,  90, 117, 124 },
        { 139, 120,  96,  32,   8,   6,   4,  18,  42, 106, 130, 141 },
        { 137, 122,  98,  34,  10,   0,   2,  16,  40, 104, 128, 143 },
        { 132, 113,  82,  50,  24,  12,  14,  26,  56,  88, 119, 134 },
        { 108,  92,  73,  64,  52,  36,  38,  54,  66,  79,  94, 110 },
        {  44,  60,  68,  74,  84, 100, 102,  86,  72,  70,  62,  46 },
        {  20,  28,  58,  90, 114, 124, 126, 112,  80,  48,  30,  22 },
        {   4,  18,  42, 106, 130, 138, 136, 120,  96,  32,   8,   6 },
    };

    bool isBlank (const std::vector<Flipbook::Index>& pixels)
    {
        return std::all_of (pixels.begin(), pixels.end(), [] (Flipbook::Index p) { return p == Flipbook::clear; });
    }

    juce::String cellPath (int layer, int frame)
    {
        return "cells/L" + juce::String (layer) + "F" + juce::String (frame);
    }

    Flipbook::Palette defaultColours()
    {
        Flipbook::Palette colours;

        for (const auto colour : defaultPalette)
            colours.push_back (juce::Colour (colour));

        return colours;
    }
} // namespace

bool Flipbook::toneCovers (Tone tone, int x, int y)
{
    // How many of the tile's 144 pixels each tone paints: 9.7, 25, 50, 75%.
    int painted = screenSize * screenSize;

    switch (tone)
    {
        case Tone::solid:   return true;
        case Tone::dots10:  painted = 14;  break;
        case Tone::dots25:  painted = 36;  break;
        case Tone::dots50:  painted = 72;  break;
        case Tone::dots75:  painted = 108; break;
    }

    // Negative coordinates (a stamp off the canvas's edge) wrap like the rest.
    const auto wrap = [] (int v) { return ((v % screenSize) + screenSize) % screenSize; };
    return dotScreen[wrap (y)][wrap (x)] < painted;
}

juce::Colour Flipbook::getDefaultColour (Index index)
{
    if (index == clear || index > numDefaultColours)
        return juce::Colours::transparentBlack;

    return juce::Colour (defaultPalette[(size_t) index - 1]);
}

Flipbook::Index Flipbook::nearestColour (const Palette& palette, juce::Colour colour)
{
    Index nearest = 1;
    int best = std::numeric_limits<int>::max();

    for (size_t i = 0; i < palette.size() && best > 0; ++i)
    {
        const auto c = palette[i];
        const auto dr = c.getRed() - colour.getRed(), dg = c.getGreen() - colour.getGreen(),
                   db = c.getBlue() - colour.getBlue();

        if (const auto d = dr * dr + dg * dg + db * db; d < best)
        {
            best = d;
            nearest = (Index) (i + 1);
        }
    }

    return nearest;
}

juce::Colour Flipbook::getColour (Index index) const
{
    if (index == clear || index > getNumColours())
        return juce::Colours::transparentBlack;

    return colours[(size_t) index - 1];
}

void Flipbook::setColour (Index index, juce::Colour colour)
{
    if (index != clear && index <= getNumColours())
        colours[(size_t) index - 1] = colour.withAlpha (1.0f);
}

Flipbook::Flipbook (Shape shapeToUse)
    : shape (shapeToUse), colours (defaultColours())
{
    layers.push_back ({ true, { nullptr } });
}

Flipbook::Flipbook (const Palette& palette, Shape shapeToUse)
    : shape (shapeToUse)
{
    layers.push_back ({ true, { nullptr } });

    for (const auto colour : palette)
        if (colours.size() < (size_t) maxColours)
            colours.push_back (colour.withAlpha (1.0f));

    // The defaults it has not got, then (one that has them all, and is still
    // short, says some colour twice) any of them.
    for (const bool any : { false, true })
        for (const auto colour : defaultColours())
            if (colours.size() < (size_t) numDefaultColours
                 && (any || std::find (colours.begin(), colours.end(), colour) == colours.end()))
                colours.push_back (colour);
}

//==============================================================================
Flipbook::Pixels::Pixels (const std::vector<Index>& indices)
{
    if (std::any_of (indices.begin(), indices.end(), [] (Index i) { return i > 0xff; }))
    {
        wide = indices;
        return;
    }

    narrow.resize (indices.size());
    std::transform (indices.begin(), indices.end(), narrow.begin(), [] (Index i) { return (std::uint8_t) i; });
}

std::vector<Flipbook::Index> Flipbook::Pixels::toIndices() const
{
    return wide.empty() ? std::vector<Index> (narrow.begin(), narrow.end()) : wide;
}

juce::MemoryBlock Flipbook::Pixels::toBytes() const
{
    if (wide.empty())
        return { narrow.data(), narrow.size() };

    juce::MemoryBlock bytes (wide.size() * 2);

    for (size_t i = 0; i < wide.size(); ++i)
    {
        bytes[i * 2] = (char) (wide[i] & 0xff);
        bytes[i * 2 + 1] = (char) (wide[i] >> 8);
    }

    return bytes;
}

const juce::MemoryBlock& Flipbook::Pixels::toDeflated() const
{
    std::call_once (deflatedMade, [this]
    {
        juce::MemoryOutputStream out (deflated, false);
        juce::GZIPCompressorOutputStream zlib (out, 6);
        const auto bytes = toBytes();
        zlib.write (bytes.getData(), bytes.getSize());
    });

    return deflated;
}

std::shared_ptr<const Flipbook::Pixels> Flipbook::Pixels::fromDeflated (const juce::MemoryBlock& data, int numColours)
{
    juce::MemoryInputStream in (data, false);
    juce::GZIPDecompressorInputStream zlib (in);
    std::vector<std::uint8_t> bytes ((size_t) numPixels * 2, 0);
    int size = 0;

    while (size < (int) bytes.size())
    {
        const auto got = zlib.read (bytes.data() + size, (int) bytes.size() - size);

        if (got <= 0)
            break;

        size += got;
    }

    if (size != numPixels && size != 2 * numPixels)
        return nullptr;

    // A colour the flipbook does not have is no paint at all.
    std::vector<Index> indices ((size_t) numPixels, clear);
    bool asRead = true;

    for (size_t i = 0; i < indices.size(); ++i)
    {
        const auto p = size == numPixels ? (int) bytes[i] : bytes[i * 2] | (bytes[i * 2 + 1] << 8);

        if (p <= numColours)
            indices[i] = (Index) p;
        else
            asRead = false;
    }

    auto pixels = std::make_shared<const Pixels> (indices);

    if (asRead)
        std::call_once (pixels->deflatedMade, [&] { pixels->deflated = data; });

    return pixels;
}

//==============================================================================
void Flipbook::insertFrame (int at)
{
    if (numFrames >= maxFrames)
        return;

    at = juce::jlimit (0, numFrames, at);

    for (auto& layer : layers)
        layer.cells.insert (layer.cells.begin() + at, nullptr);

    ++numFrames;
}

void Flipbook::insertFrameCopy (int at, int copyOf)
{
    if (numFrames >= maxFrames || copyOf < 0 || copyOf >= numFrames)
        return;

    const auto cells = copyFrame (copyOf);
    insertFrame (at);
    pasteFrame (juce::jlimit (0, numFrames - 1, at), cells);
}

void Flipbook::removeFrame (int index)
{
    if (index < 0 || index >= numFrames)
        return;

    if (numFrames == 1)
    {
        for (auto& layer : layers)
            layer.cells[0] = nullptr;

        return;
    }

    for (auto& layer : layers)
        layer.cells.erase (layer.cells.begin() + index);

    --numFrames;
}

void Flipbook::moveFrame (int from, int to)
{
    if (from < 0 || from >= numFrames || to < 0 || to >= numFrames || from == to)
        return;

    for (auto& layer : layers)
    {
        auto cell = layer.cells[(size_t) from];
        layer.cells.erase (layer.cells.begin() + from);
        layer.cells.insert (layer.cells.begin() + to, cell);
    }
}

std::vector<Flipbook::Cell> Flipbook::copyFrame (int frame) const
{
    std::vector<Cell> cells;

    if (frame >= 0 && frame < numFrames)
        for (const auto& layer : layers)
            cells.push_back (layer.cells[(size_t) frame]);

    return cells;
}

void Flipbook::pasteFrame (int frame, const std::vector<Cell>& cells)
{
    if (frame < 0 || frame >= numFrames)
        return;

    for (size_t i = 0; i < layers.size(); ++i)
        layers[i].cells[(size_t) frame] = i < cells.size() ? cells[i] : nullptr;
}

std::vector<Flipbook::Index> Flipbook::matchPalette (const Palette& from) const
{
    std::vector<Index> indices { clear };

    // The same palette is index for index, even where it says a colour twice.
    for (size_t i = 0; i < from.size(); ++i)
        indices.push_back (from == colours ? (Index) (i + 1) : nearestColour (colours, from[i]));

    return indices;
}

Flipbook::Cell Flipbook::recoloured (const Cell& cell, const std::vector<Index>& indices)
{
    if (cell == nullptr)
        return nullptr;

    auto pixels = cell->toIndices();

    for (auto& p : pixels)
        p = p < indices.size() ? indices[p] : clear;

    return std::make_shared<const Pixels> (pixels);
}

Flipbook::Cell Flipbook::refitted (const Cell& cell, Shape from, Shape to)
{
    if (cell == nullptr || from == to)
        return cell;

    const auto fitted = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                            .appliedTo (canvasOf (from), canvasOf (to));
    Flipbook placed (to);
    placed.pastePatch (0, 0, { canvasOf (from), cell->toIndices() }, fitted);
    return placed.cellAt (0, 0);
}

//==============================================================================
void Flipbook::insertLayer (int at)
{
    if (! canAddLayer())
        return;

    at = juce::jlimit (0, getNumLayers(), at);
    layers.insert (layers.begin() + at, Layer { true, std::vector<Cell> ((size_t) numFrames) });
}

void Flipbook::duplicateLayer (int index)
{
    if (! canAddLayer() || index < 0 || index >= getNumLayers())
        return;

    const auto copy = layers[(size_t) index];
    layers.insert (layers.begin() + index + 1, copy);
}

void Flipbook::removeLayer (int index)
{
    if (index < 0 || index >= getNumLayers())
        return;

    if (getNumLayers() == 1)
    {
        layers[0] = Layer { true, std::vector<Cell> ((size_t) numFrames) };
        return;
    }

    layers.erase (layers.begin() + index);
}

void Flipbook::moveLayer (int from, int to)
{
    const auto n = getNumLayers();

    if (from < 0 || from >= n || to < 0 || to >= n || from == to)
        return;

    auto layer = layers[(size_t) from];
    layers.erase (layers.begin() + from);
    layers.insert (layers.begin() + to, std::move (layer));
}

void Flipbook::setLayerVisible (int index, bool visible)
{
    if (index >= 0 && index < getNumLayers())
        layers[(size_t) index].visible = visible;
}

//==============================================================================
std::vector<Flipbook::Index> Flipbook::editable (int layer, int frame) const
{
    if (const auto& cell = layers[(size_t) layer].cells[(size_t) frame])
        return cell->toIndices();

    return std::vector<Index> ((size_t) numPixels, clear);
}

void Flipbook::store (int layer, int frame, const std::vector<Index>& pixels)
{
    cellAt (layer, frame) = isBlank (pixels) ? nullptr : std::make_shared<const Pixels> (pixels);
}

void Flipbook::drawLine (int layer, int frame, juce::Point<int> from, juce::Point<int> to, const Brush& brush)
{
    const int width = getWidth(), height = getHeight();
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || brush.tool == Tool::fill)
        return;

    // Erasing a frame with nothing on it is nothing to do.
    if (brush.tool == Tool::eraser && layers[(size_t) layer].cells[(size_t) frame] == nullptr)
        return;

    auto pixels = editable (layer, frame);
    const auto paint = brush.tool == Tool::eraser ? clear : brush.colour;

    // The stamp: a disc of the brush's diameter.
    const auto radius = brush.size / 2.0;
    const auto reach = (int) std::ceil (radius);
    std::vector<juce::Point<int>> stamp;

    for (int dy = -reach; dy <= reach; ++dy)
        for (int dx = -reach; dx <= reach; ++dx)
            if (dx * dx + dy * dy <= radius * radius + 0.25)
                stamp.push_back ({ dx, dy });

    auto stampAt = [&] (int cx, int cy)
    {
        for (const auto& offset : stamp)
        {
            const int x = cx + offset.x, y = cy + offset.y;

            if (x < 0 || y < 0 || x >= width || y >= height || ! toneCovers (brush.tone, x, y))
                continue;

            pixels[(size_t) (y * width + x)] = paint;
        }
    };

    // Bresenham, stamping at every step: no gaps however fast the pointer.
    int x0 = from.x, y0 = from.y;
    const int dx = std::abs (to.x - x0), dy = -std::abs (to.y - y0);
    const int sx = x0 < to.x ? 1 : -1, sy = y0 < to.y ? 1 : -1;
    int error = dx + dy;

    for (;;)
    {
        stampAt (x0, y0);

        if (x0 == to.x && y0 == to.y)
            break;

        const int twice = 2 * error;

        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= dx) { error += dx; y0 += sy; }
    }

    store (layer, frame, pixels);
}

void Flipbook::fill (int layer, int frame, juce::Point<int> at, const Brush& brush)
{
    const int width = getWidth(), height = getHeight();
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames
         || at.x < 0 || at.y < 0 || at.x >= width || at.y >= height)
        return;

    auto pixels = editable (layer, frame);
    const auto target = pixels[(size_t) (at.y * width + at.x)];
    const auto paint = brush.colour;

    if (target == paint && brush.tone == Tone::solid)
        return;

    // Which pixels the area is, found before anything is painted: a toned
    // fill leaves gaps of the old colour, which must not stop the search.
    std::vector<bool> inArea ((size_t) numPixels, false);
    std::vector<int> stack { at.y * width + at.x };
    inArea[(size_t) stack.back()] = true;

    while (! stack.empty())
    {
        const auto index = stack.back();
        stack.pop_back();
        const int x = index % width, y = index / width;

        auto visit = [&] (int nx, int ny)
        {
            if (nx < 0 || ny < 0 || nx >= width || ny >= height)
                return;

            const auto n = ny * width + nx;

            if (! inArea[(size_t) n] && pixels[(size_t) n] == target)
            {
                inArea[(size_t) n] = true;
                stack.push_back (n);
            }
        };

        visit (x - 1, y);
        visit (x + 1, y);
        visit (x, y - 1);
        visit (x, y + 1);
    }

    for (int i = 0; i < numPixels; ++i)
        if (inArea[(size_t) i] && toneCovers (brush.tone, i % width, i / width))
            pixels[(size_t) i] = paint;

    store (layer, frame, pixels);
}

//==============================================================================
bool Flipbook::Selection::contains (int x, int y) const
{
    if (! area.contains (x, y))
        return false;

    return inside[(size_t) ((y - area.getY()) * area.getWidth() + (x - area.getX()))];
}

Flipbook::Selection Flipbook::Selection::rectangle (juce::Rectangle<int> r, Shape canvas)
{
    Selection selection;
    selection.area = r.getIntersection (canvasOf (canvas));
    selection.inside.assign ((size_t) (selection.area.getWidth() * selection.area.getHeight()), true);
    return selection;
}

Flipbook::Selection Flipbook::Selection::lasso (const std::vector<juce::Point<int>>& points, Shape canvasShape)
{
    if (points.size() < 3)
        return {};

    const int width = canvasOf (canvasShape).getWidth(), height = canvasOf (canvasShape).getHeight();
    std::vector<bool> canvas ((size_t) numPixels, false);
    auto mark = [&canvas, width, height] (int x, int y)
    {
        if (x >= 0 && y >= 0 && x < width && y < height)
            canvas[(size_t) (y * width + x)] = true;
    };

    // Inside: each row's pixel centres between crossings of the loop,
    // taken in pairs (even-odd, so a loop drawn over itself leaves the
    // overlap out, as in any paint program).
    for (int y = 0; y < height; ++y)
    {
        const auto cy = (float) y + 0.5f;
        std::vector<float> crossings;

        for (size_t i = 0; i < points.size(); ++i)
        {
            const auto a = points[i].toFloat() + juce::Point<float> (0.5f, 0.5f);
            const auto b = points[(i + 1) % points.size()].toFloat() + juce::Point<float> (0.5f, 0.5f);

            if ((a.y <= cy) != (b.y <= cy))
                crossings.push_back (a.x + (cy - a.y) / (b.y - a.y) * (b.x - a.x));
        }

        std::sort (crossings.begin(), crossings.end());

        for (size_t i = 0; i + 1 < crossings.size(); i += 2)
            for (int x = juce::jmax (0, (int) std::ceil (crossings[i] - 0.5f));
                 x <= juce::jmin (width - 1, (int) std::floor (crossings[i + 1] - 0.5f)); ++x)
                mark (x, y);
    }

    // And the loop itself, every pixel it passes over.
    for (size_t i = 0; i < points.size(); ++i)
    {
        auto p = points[i];
        const auto to = points[(i + 1) % points.size()];
        const int dx = std::abs (to.x - p.x), dy = -std::abs (to.y - p.y);
        const int sx = p.x < to.x ? 1 : -1, sy = p.y < to.y ? 1 : -1;
        int error = dx + dy;

        for (;;)
        {
            mark (p.x, p.y);

            if (p == to)
                break;

            const int twice = 2 * error;
            if (twice >= dy) { error += dy; p.x += sx; }
            if (twice <= dx) { error += dx; p.y += sy; }
        }
    }

    // Trimmed to what it holds.
    int left = width, top = height, right = -1, bottom = -1;

    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (canvas[(size_t) (y * width + x)])
            {
                left = juce::jmin (left, x);
                right = juce::jmax (right, x);
                top = juce::jmin (top, y);
                bottom = juce::jmax (bottom, y);
            }

    Selection selection;

    if (right < 0)
        return selection;

    selection.area = juce::Rectangle<int>::leftTopRightBottom (left, top, right + 1, bottom + 1);

    for (int y = top; y <= bottom; ++y)
        for (int x = left; x <= right; ++x)
            selection.inside.push_back (canvas[(size_t) (y * width + x)]);

    return selection;
}

juce::Path Flipbook::Selection::getOutline() const
{
    juce::Path path;

    if (isEmpty())
        return path;

    const auto in = [this] (int x, int y) { return contains (x, y); };

    // Horizontal edges, row by row, a run of them joined into one line; then
    // the vertical ones, column by column, the same way.
    for (int y = area.getY(); y <= area.getBottom(); ++y)
    {
        for (int x = area.getX(); x < area.getRight();)
        {
            if (in (x, y) == in (x, y - 1)) { ++x; continue; }

            const auto start = x;
            const auto above = in (x, y - 1);

            while (x < area.getRight() && in (x, y) != in (x, y - 1) && in (x, y - 1) == above)
                ++x;

            path.startNewSubPath ((float) start, (float) y);
            path.lineTo ((float) x, (float) y);
        }
    }

    for (int x = area.getX(); x <= area.getRight(); ++x)
    {
        for (int y = area.getY(); y < area.getBottom();)
        {
            if (in (x, y) == in (x - 1, y)) { ++y; continue; }

            const auto start = y;
            const auto left = in (x - 1, y);

            while (y < area.getBottom() && in (x, y) != in (x - 1, y) && in (x - 1, y) == left)
                ++y;

            path.startNewSubPath ((float) x, (float) start);
            path.lineTo ((float) x, (float) y);
        }
    }

    return path;
}

Flipbook::Patch Flipbook::copySelection (int layer, int frame, const Selection& selection) const
{
    const int width = getWidth();
    Patch patch;

    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || selection.isEmpty())
        return patch;

    patch.area = selection.area;
    patch.pixels.assign ((size_t) (patch.area.getWidth() * patch.area.getHeight()), clear);

    if (const auto& cell = layers[(size_t) layer].cells[(size_t) frame])
    {
        size_t i = 0;

        for (int y = patch.area.getY(); y < patch.area.getBottom(); ++y)
            for (int x = patch.area.getX(); x < patch.area.getRight(); ++x, ++i)
                if (selection.inside[i])
                    patch.pixels[i] = (*cell)[(size_t) (y * width + x)];
    }

    return patch;
}

void Flipbook::clearSelection (int layer, int frame, const Selection& selection)
{
    const int width = getWidth();
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || selection.isEmpty()
         || layers[(size_t) layer].cells[(size_t) frame] == nullptr)
        return;

    auto pixels = editable (layer, frame);
    size_t i = 0;

    for (int y = selection.area.getY(); y < selection.area.getBottom(); ++y)
        for (int x = selection.area.getX(); x < selection.area.getRight(); ++x, ++i)
            if (selection.inside[i])
                pixels[(size_t) (y * width + x)] = clear;

    store (layer, frame, pixels);
}

void Flipbook::pastePatch (int layer, int frame, const Patch& patch, juce::Rectangle<int> to)
{
    const int width = getWidth();
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || patch.isEmpty() || to.isEmpty())
        return;

    const auto visible = to.getIntersection (getCanvas());

    if (visible.isEmpty())
        return;

    auto pixels = editable (layer, frame);
    const auto sw = patch.area.getWidth(), sh = patch.area.getHeight();

    for (int y = visible.getY(); y < visible.getBottom(); ++y)
    {
        // The source row under this row's centre: in whole numbers, so
        // twice the size is exactly each row twice.
        const auto sy = ((2 * (y - to.getY()) + 1) * sh) / (2 * to.getHeight());

        for (int x = visible.getX(); x < visible.getRight(); ++x)
        {
            const auto sx = ((2 * (x - to.getX()) + 1) * sw) / (2 * to.getWidth());

            if (const auto p = patch.pixels[(size_t) (sy * sw + sx)]; p != clear)
                pixels[(size_t) (y * width + x)] = p;
        }
    }

    store (layer, frame, pixels);
}

//==============================================================================
juce::Image Flipbook::render (int frame) const
{
    const int width = getWidth(), height = getHeight();
    juce::Image image (juce::Image::ARGB, width, height, true);

    if (frame < 0 || frame >= numFrames)
        return image;

    // Top layer first: the first paint found at a pixel is the one seen.
    std::vector<const Pixels*> visible;

    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer)
        if (layer->visible)
            if (const auto& cell = layer->cells[(size_t) frame])
                visible.push_back (cell.get());

    const auto paper = (paperShown ? paperColour : juce::Colours::transparentBlack).getPixelARGB();
    std::vector<juce::PixelARGB> inks;

    for (const auto colour : colours)
        inks.push_back (colour.getPixelARGB());

    juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const auto index = (size_t) (y * width + x);
            auto colour = paper;

            for (const auto* cell : visible)
            {
                if (const auto p = (*cell)[index]; p != clear && p <= inks.size())
                {
                    colour = inks[(size_t) p - 1];
                    break;
                }
            }

            colour.premultiply();
            *reinterpret_cast<juce::PixelARGB*> (data.getPixelPointer (x, y)) = colour;
        }
    }

    return image;
}

bool Flipbook::isFrameEmpty (int frame) const
{
    return std::all_of (layers.begin(), layers.end(),
                        [frame] (const Layer& l) { return l.cells[(size_t) frame] == nullptr; });
}

//==============================================================================
namespace
{
    // The block a flipbook's GIF carries its drawing in: an application
    // extension, named as GIF89a asks (eight letters, three of version).
    // The second is a palette of more than twenty (see formatVersion).
    constexpr char carveBlockName[] = "CARVEFLP1.0", largePaletteBlockName[] = "CARVEFLP2.0";
    constexpr int carveBlockNameLength = 11;

    // The bits an index into a colour table of `entries` takes; 32 at least,
    // which is clear, twenty colours and the paper.
    int tableBitsFor (int entries)
    {
        int bits = 5;

        while ((1 << bits) < entries)
            ++bits;

        return bits;
    }

    void writeShort (juce::MemoryOutputStream& out, int value)
    {
        out.writeByte ((char) (value & 0xff));
        out.writeByte ((char) ((value >> 8) & 0xff));
    }

    // Data as GIF sub-blocks: runs of up to 255 bytes, each with its length,
    // then an empty one to end.
    void writeSubBlocks (juce::MemoryOutputStream& out, const std::uint8_t* data, size_t size)
    {
        while (size > 0)
        {
            const auto run = std::min<size_t> (255, size);
            out.writeByte ((char) run);
            out.write (data, run);
            data += run;
            size -= run;
        }

        out.writeByte (0);
    }

    // GIF's variable-width LZW, as every decoder reads it: the table is
    // started over (a clear code) before it fills.
    std::vector<std::uint8_t> compress (const std::vector<std::uint8_t>& pixels, int minCodeSize)
    {
        std::vector<std::uint8_t> out;
        const int clearCode = 1 << minCodeSize;
        const int endCode = clearCode + 1;
        int nextCode = endCode + 1;
        int codeSize = minCodeSize + 1;

        std::uint32_t bits = 0;
        int numBits = 0;

        auto emit = [&] (int code)
        {
            bits |= (std::uint32_t) code << numBits;
            numBits += codeSize;

            while (numBits >= 8)
            {
                out.push_back ((std::uint8_t) (bits & 0xff));
                bits >>= 8;
                numBits -= 8;
            }
        };

        // (prefix code << 8 | next byte) -> code, hashed into twice as many
        // places as there can be codes. A flipbook is every pixel of every
        // frame through here at each save, and std::unordered_map took ten
        // times as long.
        constexpr std::uint32_t numSlots = 8192, noKey = 0xffffffff;
        std::vector<std::uint32_t> keys (numSlots, noKey);
        std::vector<int> codes (numSlots, 0);

        const auto slotOf = [&keys] (std::uint32_t key)
        {
            auto slot = (key * 2654435761u) >> 19;

            while (keys[slot] != noKey && keys[slot] != key)
                slot = (slot + 1) % numSlots;

            return slot;
        };

        emit (clearCode);

        if (pixels.empty())
        {
            emit (endCode);
        }
        else
        {
            int prefix = pixels.front();

            for (size_t i = 1; i < pixels.size(); ++i)
            {
                const auto next = pixels[i];
                const auto key = ((std::uint32_t) prefix << 8) | next;

                const auto slot = slotOf (key);

                if (keys[slot] == key)
                {
                    prefix = codes[slot];
                    continue;
                }

                emit (prefix);

                if (nextCode < 4095)
                {
                    keys[slot] = key;
                    codes[slot] = nextCode++;

                    if (nextCode > (1 << codeSize) && codeSize < 12)
                        ++codeSize;
                }
                else
                {
                    emit (clearCode);
                    std::fill (keys.begin(), keys.end(), noKey);
                    nextCode = endCode + 1;
                    codeSize = minCodeSize + 1;
                }

                prefix = next;
            }

            emit (prefix);
            emit (endCode);
        }

        if (numBits > 0)
            out.push_back ((std::uint8_t) (bits & 0xff));

        return out;
    }

    // A picture of the GIF: which part of the canvas, as indices into a
    // colour table of its own.
    struct Picture
    {
        juce::Rectangle<int> area;
        std::vector<std::uint8_t> pixels;
        std::vector<juce::Colour> table;
        bool hasClear = false;   // at 0
    };

    // For a flipbook with more to show than one table holds -- 256 colours,
    // clear and the paper are two too many -- each frame with the colours it
    // uses, of `inks` (by index; clear at 0). The frame is cut to what is
    // painted, so that the space around a picture is not a colour of it.
    // Should there still be too many, the least used are shown as the colour
    // nearest them: here only, not in the drawing.
    Picture pictureOf (const std::vector<Flipbook::Index>& flat, juce::Rectangle<int> canvas, const std::vector<juce::Colour>& inks)
    {
        const int w = canvas.getWidth(), h = canvas.getHeight();
        int left = w, top = h, right = 0, bottom = 0;
        std::vector<int> uses (inks.size(), 0);

        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (const auto p = flat[(size_t) (y * w + x)]; p != Flipbook::clear)
                {
                    ++uses[p];
                    left = std::min (left, x);
                    right = std::max (right, x + 1);
                    top = std::min (top, y);
                    bottom = std::max (bottom, y + 1);
                }

        Picture picture;
        picture.area = right > 0 ? juce::Rectangle<int>::leftTopRightBottom (left, top, right, bottom)
                                 : juce::Rectangle<int> (1, 1);   // nothing painted: one clear pixel

        std::vector<size_t> used;
        int painted = 0;

        for (size_t i = 1; i < uses.size(); ++i)
            if (uses[i] > 0)
            {
                used.push_back (i);
                painted += uses[i];
            }

        picture.hasClear = painted < picture.area.getWidth() * picture.area.getHeight();
        const auto room = (size_t) (picture.hasClear ? 255 : 256);
        std::stable_sort (used.begin(), used.end(), [&uses] (size_t a, size_t b) { return uses[a] > uses[b]; });

        const auto kept = std::min (room, used.size());
        std::vector<std::uint8_t> entryOf (inks.size(), 0);

        if (picture.hasClear)
            picture.table.push_back (juce::Colours::black);

        const auto first = picture.table.size();

        for (size_t i = 0; i < kept; ++i)
        {
            entryOf[used[i]] = (std::uint8_t) picture.table.size();
            picture.table.push_back (inks[used[i]]);
        }

        const std::vector<juce::Colour> shown (picture.table.begin() + (std::ptrdiff_t) first, picture.table.end());

        for (size_t i = kept; i < used.size(); ++i)
            entryOf[used[i]] = (std::uint8_t) (first + Flipbook::nearestColour (shown, inks[used[i]]) - 1);

        for (int y = picture.area.getY(); y < picture.area.getBottom(); ++y)
            for (int x = picture.area.getX(); x < picture.area.getRight(); ++x)
                picture.pixels.push_back (entryOf[flat[(size_t) (y * w + x)]]);

        return picture;
    }

    // Where a flipbook's block starts in a GIF (the first of its sub-blocks),
    // or -1. It is looked for only among the extensions ahead of the first
    // frame, which is where save() puts it, so the head of the file is
    // enough to answer.
    long findCarveBlock (const std::uint8_t* data, size_t size)
    {
        if (size < 13 || (std::memcmp (data, "GIF89a", 6) != 0 && std::memcmp (data, "GIF87a", 6) != 0))
            return -1;

        size_t pos = 13;

        if (data[10] & 0x80)
            pos += 3u * (1u << ((data[10] & 7) + 1));

        while (pos + 2 < size && data[pos] == 0x21)
        {
            const auto label = data[pos + 1];

            if (label == 0xff && pos + 3 + carveBlockNameLength <= size && data[pos + 2] == carveBlockNameLength
                 && (std::memcmp (data + pos + 3, carveBlockName, carveBlockNameLength) == 0
                      || std::memcmp (data + pos + 3, largePaletteBlockName, carveBlockNameLength) == 0))
                return (long) (pos + 3 + carveBlockNameLength);

            // Some other extension: skipped, sub-block by sub-block.
            pos += 2;

            while (pos < size && data[pos] != 0)
                pos += 1u + data[pos];

            ++pos;
        }

        return -1;
    }
} // namespace

std::vector<Flipbook::Index> Flipbook::flatten (int frame) const
{
    std::vector<Index> pixels ((size_t) numPixels, paperShown ? paperIndex() : clear);

    for (const auto& layer : layers)
        if (layer.visible)
            if (const auto& cell = layer.cells[(size_t) frame])
                for (size_t i = 0; i < pixels.size(); ++i)
                    if (const auto p = (*cell)[i]; p != clear && p <= getNumColours())
                        pixels[i] = p;

    return pixels;
}

juce::MemoryBlock Flipbook::toArchive() const
{
    juce::XmlElement description ("FLIPBOOK");
    description.setAttribute ("version", needsLargePalette() ? 2 : 1);
    description.setAttribute ("width", getWidth());
    description.setAttribute ("height", getHeight());
    description.setAttribute ("frames", numFrames);

    juce::StringArray palette;

    for (const auto colour : colours)
        palette.add (juce::String::toHexString ((int) colour.getARGB()).paddedLeft ('0', 8));

    description.setAttribute ("palette", palette.joinIntoString (" "));
    description.setAttribute ("paperShown", paperShown);
    description.setAttribute ("paperColour", juce::String::toHexString ((int) paperColour.getARGB()).paddedLeft ('0', 8));

    // Left out where it was never chosen. Builds from before this pass over
    // it, and drop it when they save, so the format's version stays as it is.
    if (frameRate)
        description.setAttribute ("fps", *frameRate);

    // For builds from before the paper had a colour of its own, which read
    // only this: the paper as the nearest colour of the palette they had,
    // or none. They also draw in their own palette, not this one.
    description.setAttribute ("paper", paperShown ? (int) nearestColour (defaultColours(), paperColour) : (int) clear);

    for (const auto& layer : layers)
        description.createNewChildElement ("LAYER")->setAttribute ("visible", layer.visible);

    juce::ZipFile::Builder zip;
    const auto now = juce::Time::getCurrentTime();
    const auto xml = description.toString();
    zip.addEntry (std::make_unique<juce::MemoryInputStream> (xml.toRawUTF8(), xml.getNumBytesAsUTF8(), true), 9, "flipbook.xml", now);

    for (int l = 0; l < getNumLayers(); ++l)
        for (int f = 0; f < numFrames; ++f)
            if (const auto& cell = layers[(size_t) l].cells[(size_t) f])
                {
                if (needsLargePalette())
                    zip.addEntry (std::make_unique<juce::MemoryInputStream> (cell->toDeflated(), false), 0, cellPath (l, f), now);
                else
                    zip.addEntry (std::make_unique<juce::MemoryInputStream> (cell->toBytes(), true), 9, cellPath (l, f), now);
            }

    juce::MemoryOutputStream out;
    zip.writeToStream (out, nullptr);
    return out.getMemoryBlock();
}

juce::MemoryBlock Flipbook::toGif (double frameSeconds) const
{
    juce::MemoryOutputStream out;
    out.write ("GIF89a", 6);

    // Every colour a pixel can be, by index: clear, the palette, the paper.
    std::vector<juce::Colour> inks { juce::Colours::black };
    inks.insert (inks.end(), colours.begin(), colours.end());
    inks.push_back (paperColour);

    // The screen: our size, background clear, and one table for every frame
    // where it holds them all. Where it does not, each frame has its own.
    const bool shared = inks.size() <= 256;
    const auto tableBits = tableBitsFor (juce::jmin (256, (int) inks.size()));

    const auto writeTable = [&out, tableBits] (const std::vector<juce::Colour>& table)
    {
        for (size_t i = 0; i < (size_t) 1 << tableBits; ++i)
        {
            const auto colour = i < table.size() ? table[i] : juce::Colours::black;
            out.writeByte ((char) colour.getRed());
            out.writeByte ((char) colour.getGreen());
            out.writeByte ((char) colour.getBlue());
        }
    };

    writeShort (out, getWidth());
    writeShort (out, getHeight());
    out.writeByte ((char) ((shared ? 0x80 : 0) | 0x70 | (tableBits - 1)));
    out.writeByte (0);
    out.writeByte (0);

    if (shared)
        writeTable (inks);

    // The drawing, first, where isFlipbookData looks for it.
    {
        out.writeByte (0x21);
        out.writeByte ((char) 0xff);
        out.writeByte (carveBlockNameLength);
        out.write (needsLargePalette() ? largePaletteBlockName : carveBlockName, carveBlockNameLength);
        const auto archive = toArchive();
        writeSubBlocks (out, static_cast<const std::uint8_t*> (archive.getData()), archive.getSize());
    }

    // Loop for ever.
    if (numFrames > 1)
    {
        const std::uint8_t loop[] = { 0x21, 0xff, 0x0b, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0',
                                      0x03, 0x01, 0x00, 0x00, 0x00 };
        out.write (loop, sizeof (loop));
    }

    // Hundredths of a second, which is all GIF has: the rounding is carried
    // from frame to frame, so twelve a second comes out 8, 9, 8 and keeps
    // time. Under two, browsers slow a frame down to ten, so never under two.
    const auto centiseconds = (frameRate ? 1.0 / *frameRate : juce::jmax (1.0 / maxFrameRate, frameSeconds)) * 100.0;

    for (int frame = 0; frame < numFrames; ++frame)
    {
        const auto delay = juce::jmax (2, juce::roundToInt ((frame + 1) * centiseconds)
                                              - juce::roundToInt (frame * centiseconds));

        Picture picture;

        if (shared)
        {
            const auto flat = flatten (frame);
            picture = { getCanvas(), { flat.begin(), flat.end() }, {}, true };
        }
        else
        {
            picture = pictureOf (flatten (frame), getCanvas(), inks);
        }

        // Each frame replaces the last, clear showing through: disposal 2,
        // index 0 transparent.
        const std::uint8_t control[] = { 0x21, 0xf9, 0x04, (std::uint8_t) (picture.hasClear ? 0x09 : 0x08) };
        out.write (control, sizeof (control));
        writeShort (out, delay);
        out.writeByte ((char) clear);
        out.writeByte (0);

        out.writeByte (0x2c);
        writeShort (out, picture.area.getX());
        writeShort (out, picture.area.getY());
        writeShort (out, picture.area.getWidth());
        writeShort (out, picture.area.getHeight());
        out.writeByte ((char) (shared ? 0 : 0x80 | (tableBits - 1)));

        if (! shared)
            writeTable (picture.table);

        out.writeByte ((char) tableBits);
        const auto data = compress (picture.pixels, tableBits);
        writeSubBlocks (out, data.data(), data.size());
    }

    out.writeByte (0x3b);
    return out.getMemoryBlock();
}

bool Flipbook::save (const juce::File& file, double frameSeconds) const
{
    const auto gif = toGif (frameSeconds);
    return files::replaceFileContents (file, gif.getData(), gif.getSize());
}

bool Flipbook::isFlipbookData (const void* data, size_t size)
{
    return findCarveBlock (static_cast<const std::uint8_t*> (data), size) >= 0;
}

bool Flipbook::isFlipbookFile (const juce::File& file)
{
    if (! file.hasFileExtension ("gif"))
        return false;

    juce::FileInputStream in (file);

    if (! in.openedOk())
        return false;

    // The largest colour table there is, and room for the blocks after it.
    std::uint8_t head[13 + 3 * 256 + 128] {};
    const auto got = in.read (head, (int) sizeof (head));
    return got > 0 && isFlipbookData (head, (size_t) got);
}

std::optional<Flipbook> Flipbook::fromGif (const void* data, size_t size, bool* damaged)
{
    if (damaged != nullptr)
        *damaged = false;

    const auto* bytes = static_cast<const std::uint8_t*> (data);
    auto pos = findCarveBlock (bytes, size);

    if (pos < 0)
        return std::nullopt;

    juce::MemoryBlock archive;

    while ((size_t) pos < size && bytes[pos] != 0)
    {
        const auto run = (size_t) bytes[pos];

        if ((size_t) pos + 1 + run > size)
            return std::nullopt;   // cut short: not even the description is sure

        archive.append (bytes + pos + 1, run);
        pos += 1 + (long) run;
    }

    return fromArchive (archive, damaged);
}

std::optional<Flipbook> Flipbook::load (const juce::File& file, bool* damaged)
{
    if (damaged != nullptr)
        *damaged = false;

    juce::MemoryBlock data;

    if (! file.loadFileAsData (data))
        return std::nullopt;

    return fromGif (data.getData(), data.getSize(), damaged);
}

std::optional<Flipbook> Flipbook::fromArchive (const juce::MemoryBlock& archive, bool* damaged)
{
    if (damaged != nullptr)
        *damaged = false;

    juce::MemoryInputStream source (archive, false);
    juce::ZipFile zip (source);
    const auto* entry = zip.getEntry ("flipbook.xml");

    if (entry == nullptr)
        return std::nullopt;

    std::unique_ptr<juce::InputStream> stream (zip.createStreamForEntry (*entry));

    if (stream == nullptr)
        return std::nullopt;

    const auto description = juce::parseXML (stream->readEntireStreamAsString());

    if (description == nullptr || ! description->hasTagName ("FLIPBOOK")
         || description->getIntAttribute ("version", 1) > formatVersion)
        return std::nullopt;

    const juce::Rectangle<int> canvas (description->getIntAttribute ("width"), description->getIntAttribute ("height"));
    const auto shape = canvas == canvasOf (Shape::portrait) ? Shape::portrait : Shape::landscape;

    if (canvas != canvasOf (shape))
        return std::nullopt;

    const auto version = description->getIntAttribute ("version", 1);
    const auto palette = juce::StringArray::fromTokens (description->getStringAttribute ("palette"), false);
    Flipbook book (shape);
    book.numFrames = juce::jlimit (1, maxFrames, description->getIntAttribute ("frames", 1));

    // The palette, where the file has one: a colour it does not give (or
    // gives as nonsense) stays the default.
    if (version >= 2)
        book.colours.resize ((size_t) juce::jlimit (numDefaultColours, maxColours, palette.size()), juce::Colours::black);

    for (int i = 0; i < juce::jmin (book.getNumColours(), palette.size()); ++i)
        if (palette[i].length() == 8 && palette[i].containsOnly ("0123456789abcdefABCDEF"))
            book.setColour ((Index) (i + 1), juce::Colour ((juce::uint32) palette[i].getHexValue64()));

    // The paper. A file from before it had a colour of its own gives only
    // an index into the fixed palette (white if not even that), 0 for none:
    // read as the colour that index was, so it looks as it did.
    if (description->hasAttribute ("paperColour"))
    {
        book.paperShown = description->getBoolAttribute ("paperShown", false);
        book.setPaperColour (juce::Colour ((juce::uint32) description->getStringAttribute ("paperColour").getHexValue64()));
    }
    else
    {
        const auto legacy = (Index) juce::jlimit (0, numDefaultColours, description->getIntAttribute ("paper", legacyWhite));
        book.paperShown = legacy != clear;

        if (book.paperShown)
            book.setPaperColour (getDefaultColour (legacy));
    }

    // Nonsense is no speed at all, the same as a file without one.
    if (const auto fps = description->getIntAttribute ("fps"); fps >= 1 && fps <= maxFrameRate)
        book.frameRate = fps;

    book.layers.clear();

    for (auto* layer : description->getChildWithTagNameIterator ("LAYER"))
    {
        if (book.getNumLayers() >= maxLayers)
            break;

        book.layers.push_back ({ layer->getBoolAttribute ("visible", true),
                                 std::vector<Cell> ((size_t) book.numFrames) });
    }

    if (book.layers.empty())
        book.layers.push_back ({ true, std::vector<Cell> ((size_t) book.numFrames) });

    for (int l = 0; l < book.getNumLayers(); ++l)
    {
        for (int f = 0; f < book.numFrames; ++f)
        {
            const auto* cellEntry = zip.getEntry (cellPath (l, f));

            if (cellEntry == nullptr)
                continue;

            std::unique_ptr<juce::InputStream> cellStream (zip.createStreamForEntry (*cellEntry));

            const auto damage = [damaged]
            {
                if (damaged != nullptr)
                    *damaged = true;
            };

            // A cell the file lists but cannot give back is damage, not an
            // empty cell: an empty one is simply not in the file.
            if (version >= 2)
            {
                juce::MemoryBlock deflated;

                if (cellStream != nullptr)
                    cellStream->readIntoMemoryBlock (deflated, 8 * numPixels);

                if (auto cell = Pixels::fromDeflated (deflated, book.getNumColours()))
                    book.cellAt (l, f) = std::move (cell);
                else
                    damage();

                continue;
            }

            std::vector<std::uint8_t> bytes ((size_t) numPixels, 0);

            if (cellStream == nullptr || cellStream->read (bytes.data(), numPixels) != numPixels)
            {
                damage();
                continue;
            }

            std::vector<Index> pixels (bytes.begin(), bytes.end());

            // A colour this build does not have is no paint at all.
            for (auto& p : pixels)
                if (p > numDefaultColours)
                    p = clear;

            book.store (l, f, pixels);
        }
    }

    return book;
}

} // namespace carve::visual
