#include "Flipbook.h"

#include "base/FileWrite.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace carve::visual
{

namespace
{
    constexpr int numPixels = Flipbook::width * Flipbook::height;

    // Five rows of four: the neutrals, then warm to cool, then the in-betweens
    // a face, a sky and a shadow want. A new flipbook's; each one keeps its
    // own, changed as the user likes.
    const std::array<juce::uint32, Flipbook::numColours> defaultPalette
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

    bool isBlank (const std::vector<std::uint8_t>& pixels)
    {
        return std::all_of (pixels.begin(), pixels.end(), [] (std::uint8_t p) { return p == Flipbook::clear; });
    }

    juce::String cellPath (int layer, int frame)
    {
        return "cells/L" + juce::String (layer) + "F" + juce::String (frame);
    }

    // The default palette's index nearest a colour, by plain RGB distance.
    std::uint8_t nearestDefaultColour (juce::Colour colour)
    {
        std::uint8_t nearest = 1;
        int best = std::numeric_limits<int>::max();

        for (std::uint8_t i = 1; i <= Flipbook::numColours; ++i)
        {
            const auto c = Flipbook::getDefaultColour (i);
            const auto dr = c.getRed() - colour.getRed(), dg = c.getGreen() - colour.getGreen(),
                       db = c.getBlue() - colour.getBlue();

            if (const auto d = dr * dr + dg * dg + db * db; d < best)
            {
                best = d;
                nearest = i;
            }
        }

        return nearest;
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

juce::Colour Flipbook::getDefaultColour (std::uint8_t index)
{
    if (index == clear || index > numColours)
        return juce::Colours::transparentBlack;

    return juce::Colour (defaultPalette[(size_t) index - 1]);
}

juce::Colour Flipbook::getColour (std::uint8_t index) const
{
    if (index == clear || index > numColours)
        return juce::Colours::transparentBlack;

    return juce::Colour (colours[(size_t) index - 1]);
}

void Flipbook::setColour (std::uint8_t index, juce::Colour colour)
{
    if (index != clear && index <= numColours)
        colours[(size_t) index - 1] = colour.withAlpha (1.0f).getARGB();
}

Flipbook::Flipbook()
    : colours (defaultPalette)
{
    layers.push_back ({ true, { nullptr } });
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
std::vector<std::uint8_t> Flipbook::editable (int layer, int frame) const
{
    if (const auto& cell = layers[(size_t) layer].cells[(size_t) frame])
        return *cell;

    return std::vector<std::uint8_t> ((size_t) numPixels, clear);
}

void Flipbook::store (int layer, int frame, std::vector<std::uint8_t>&& pixels)
{
    cellAt (layer, frame) = isBlank (pixels) ? nullptr
                                             : std::make_shared<const std::vector<std::uint8_t>> (std::move (pixels));
}

void Flipbook::drawLine (int layer, int frame, juce::Point<int> from, juce::Point<int> to, const Brush& brush)
{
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

    store (layer, frame, std::move (pixels));
}

void Flipbook::fill (int layer, int frame, juce::Point<int> at, const Brush& brush)
{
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

    store (layer, frame, std::move (pixels));
}

//==============================================================================
bool Flipbook::Selection::contains (int x, int y) const
{
    if (! area.contains (x, y))
        return false;

    return inside[(size_t) ((y - area.getY()) * area.getWidth() + (x - area.getX()))];
}

Flipbook::Selection Flipbook::Selection::rectangle (juce::Rectangle<int> r)
{
    Selection selection;
    selection.area = r.getIntersection ({ 0, 0, width, height });
    selection.inside.assign ((size_t) (selection.area.getWidth() * selection.area.getHeight()), true);
    return selection;
}

Flipbook::Selection Flipbook::Selection::lasso (const std::vector<juce::Point<int>>& points)
{
    if (points.size() < 3)
        return {};

    std::vector<bool> canvas ((size_t) numPixels, false);
    auto mark = [&canvas] (int x, int y)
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
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || selection.isEmpty()
         || layers[(size_t) layer].cells[(size_t) frame] == nullptr)
        return;

    auto pixels = editable (layer, frame);
    size_t i = 0;

    for (int y = selection.area.getY(); y < selection.area.getBottom(); ++y)
        for (int x = selection.area.getX(); x < selection.area.getRight(); ++x, ++i)
            if (selection.inside[i])
                pixels[(size_t) (y * width + x)] = clear;

    store (layer, frame, std::move (pixels));
}

void Flipbook::pastePatch (int layer, int frame, const Patch& patch, juce::Rectangle<int> to)
{
    if (layer < 0 || layer >= getNumLayers() || frame < 0 || frame >= numFrames || patch.isEmpty() || to.isEmpty())
        return;

    const auto visible = to.getIntersection ({ 0, 0, width, height });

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

    store (layer, frame, std::move (pixels));
}

//==============================================================================
juce::Image Flipbook::render (int frame) const
{
    juce::Image image (juce::Image::ARGB, width, height, true);

    if (frame < 0 || frame >= numFrames)
        return image;

    // Top layer first: the first paint found at a pixel is the one seen.
    std::vector<const std::uint8_t*> visible;

    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer)
        if (layer->visible)
            if (const auto& cell = layer->cells[(size_t) frame])
                visible.push_back (cell->data());

    const auto paper = (paperShown ? paperColour : juce::Colours::transparentBlack).getPixelARGB();
    juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const auto index = y * width + x;
            auto colour = paper;

            for (const auto* cell : visible)
            {
                if (const auto p = cell[index]; p != clear)
                {
                    colour = getColour (p).getPixelARGB();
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
    constexpr char carveBlockName[] = "CARVEFLP1.0";
    constexpr int carveBlockNameLength = 11;

    // The colour table: clear at 0, then the palette, then the paper,
    // padded to 32.
    constexpr int tableBits = 5;
    constexpr int tableSize = 1 << tableBits;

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

        // (prefix code << 8 | next byte) -> code
        std::unordered_map<std::uint32_t, int> table;
        table.reserve (4096);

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

                if (const auto found = table.find (key); found != table.end())
                {
                    prefix = found->second;
                    continue;
                }

                emit (prefix);

                if (nextCode < 4095)
                {
                    table.emplace (key, nextCode++);

                    if (nextCode > (1 << codeSize) && codeSize < 12)
                        ++codeSize;
                }
                else
                {
                    emit (clearCode);
                    table.clear();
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
                 && std::memcmp (data + pos + 3, carveBlockName, carveBlockNameLength) == 0)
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

std::vector<std::uint8_t> Flipbook::flatten (int frame) const
{
    std::vector<std::uint8_t> pixels ((size_t) numPixels, paperShown ? paperIndex : clear);

    for (const auto& layer : layers)
        if (layer.visible)
            if (const auto& cell = layer.cells[(size_t) frame])
                for (size_t i = 0; i < pixels.size(); ++i)
                    if (const auto p = (*cell)[i]; p != clear)
                        pixels[i] = p;

    return pixels;
}

juce::MemoryBlock Flipbook::toArchive() const
{
    juce::XmlElement description ("FLIPBOOK");
    description.setAttribute ("version", formatVersion);
    description.setAttribute ("width", width);
    description.setAttribute ("height", height);
    description.setAttribute ("frames", numFrames);

    juce::StringArray palette;

    for (const auto colour : colours)
        palette.add (juce::String::toHexString ((int) colour).paddedLeft ('0', 8));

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
    description.setAttribute ("paper", paperShown ? (int) nearestDefaultColour (paperColour) : (int) clear);

    for (const auto& layer : layers)
        description.createNewChildElement ("LAYER")->setAttribute ("visible", layer.visible);

    juce::ZipFile::Builder zip;
    const auto now = juce::Time::getCurrentTime();
    const auto xml = description.toString();
    zip.addEntry (std::make_unique<juce::MemoryInputStream> (xml.toRawUTF8(), xml.getNumBytesAsUTF8(), true), 9, "flipbook.xml", now);

    for (int l = 0; l < getNumLayers(); ++l)
        for (int f = 0; f < numFrames; ++f)
            if (const auto& cell = layers[(size_t) l].cells[(size_t) f])
                zip.addEntry (std::make_unique<juce::MemoryInputStream> (cell->data(), cell->size(), true), 9, cellPath (l, f), now);

    juce::MemoryOutputStream out;
    zip.writeToStream (out, nullptr);
    return out.getMemoryBlock();
}

juce::MemoryBlock Flipbook::toGif (double frameSeconds) const
{
    juce::MemoryOutputStream out;
    out.write ("GIF89a", 6);

    // The screen: our size, a global table of 32, background clear.
    writeShort (out, width);
    writeShort (out, height);
    out.writeByte ((char) (0x80 | 0x70 | (tableBits - 1)));
    out.writeByte (0);
    out.writeByte (0);

    for (int index = 0; index < tableSize; ++index)
    {
        const auto colour = index >= 1 && index <= numColours ? getColour ((std::uint8_t) index)
                          : index == paperIndex               ? paperColour
                                                              : juce::Colours::black;
        out.writeByte ((char) colour.getRed());
        out.writeByte ((char) colour.getGreen());
        out.writeByte ((char) colour.getBlue());
    }

    // The drawing, first, where isFlipbookData looks for it.
    {
        out.writeByte (0x21);
        out.writeByte ((char) 0xff);
        out.writeByte (carveBlockNameLength);
        out.write (carveBlockName, carveBlockNameLength);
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

        // Each frame replaces the last, clear showing through: disposal 2,
        // index 0 transparent.
        const std::uint8_t control[] = { 0x21, 0xf9, 0x04, 0x09 };
        out.write (control, sizeof (control));
        writeShort (out, delay);
        out.writeByte ((char) clear);
        out.writeByte (0);

        out.writeByte (0x2c);
        writeShort (out, 0);
        writeShort (out, 0);
        writeShort (out, width);
        writeShort (out, height);
        out.writeByte (0);

        out.writeByte ((char) tableBits);
        const auto data = compress (flatten (frame), tableBits);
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

    std::uint8_t head[160] {};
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
         || description->getIntAttribute ("version", 1) > formatVersion
         || description->getIntAttribute ("width") != width || description->getIntAttribute ("height") != height)
        return std::nullopt;

    Flipbook book;
    book.numFrames = juce::jlimit (1, maxFrames, description->getIntAttribute ("frames", 1));

    // The palette, where the file has one: a colour it does not give (or
    // gives as nonsense) stays the default.
    const auto palette = juce::StringArray::fromTokens (description->getStringAttribute ("palette"), false);

    for (int i = 0; i < juce::jmin (numColours, palette.size()); ++i)
        if (palette[i].length() == 8 && palette[i].containsOnly ("0123456789abcdefABCDEF"))
            book.setColour ((std::uint8_t) (i + 1), juce::Colour ((juce::uint32) palette[i].getHexValue64()));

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
        const auto legacy = (std::uint8_t) juce::jlimit (0, numColours, description->getIntAttribute ("paper", legacyWhite));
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
            std::vector<std::uint8_t> pixels ((size_t) numPixels, clear);

            // A cell the file lists but cannot give back is damage, not an
            // empty cell: an empty one is simply not in the file.
            if (cellStream == nullptr || cellStream->read (pixels.data(), numPixels) != numPixels)
            {
                if (damaged != nullptr)
                    *damaged = true;

                continue;
            }

            // A colour this build does not have is no paint at all.
            for (auto& p : pixels)
                if (p > numColours)
                    p = clear;

            book.store (l, f, std::move (pixels));
        }
    }

    return book;
}

} // namespace carve::visual
