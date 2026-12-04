#include "Flipbook.h"

#include <algorithm>

namespace carve::visual
{

namespace
{
    constexpr int numPixels = Flipbook::width * Flipbook::height;

    // Five rows of four: the neutrals, then warm to cool, then the in-betweens
    // a face, a sky and a shadow want.
    const std::array<juce::uint32, Flipbook::numColours> palette
    {
        0xff1a1a1e, 0xff5a5a62, 0xffa8a8b0, 0xffffffff,
        0xffe5383b, 0xfff2862e, 0xfff6d32d, 0xff8fd14f,
        0xff2e9e57, 0xff1fb5a8, 0xff4fb3f0, 0xff2f5ed8,
        0xff4b3aa8, 0xff8e44c8, 0xfff27ab8, 0xff8a5a3b,
        0xffc99a6b, 0xfff6c9a8, 0xfff3e7c9, 0xff1f2a5a,
    };

    constexpr std::uint8_t white = 4;

    bool toneCovers (Flipbook::Tone tone, int x, int y)
    {
        switch (tone)
        {
            case Flipbook::Tone::solid:     return true;
            case Flipbook::Tone::dither50:  return ((x + y) & 1) == 0;
            case Flipbook::Tone::dither25:  return (x & 1) == 0 && (y & 1) == 0;
            case Flipbook::Tone::stripes:   return (y & 2) == 0;
        }

        return true;
    }

    bool isBlank (const std::vector<std::uint8_t>& pixels)
    {
        return std::all_of (pixels.begin(), pixels.end(), [] (std::uint8_t p) { return p == Flipbook::clear; });
    }

    juce::String cellPath (int layer, int frame)
    {
        return "cells/L" + juce::String (layer) + "F" + juce::String (frame);
    }
} // namespace

juce::Colour Flipbook::getColour (std::uint8_t index)
{
    if (index == clear || index > numColours)
        return juce::Colours::transparentBlack;

    return juce::Colour (palette[(size_t) index - 1]);
}

Flipbook::Flipbook()
{
    layers.push_back ({ true, { nullptr } });
    paper = white;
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

    const auto paperColour = getColour (paper).getPixelARGB();
    juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const auto index = y * width + x;
            auto colour = paperColour;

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
bool Flipbook::save (const juce::File& file) const
{
    juce::XmlElement description ("FLIPBOOK");
    description.setAttribute ("version", formatVersion);
    description.setAttribute ("width", width);
    description.setAttribute ("height", height);
    description.setAttribute ("frames", numFrames);
    description.setAttribute ("paper", (int) paper);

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

    // Written beside the file and moved over it, so a failed write leaves
    // the last good one.
    juce::TemporaryFile temp (file);

    {
        juce::FileOutputStream out (temp.getFile());

        if (! out.openedOk() || ! zip.writeToStream (out, nullptr))
            return false;
    }

    return temp.overwriteTargetFileWithTemporary();
}

std::optional<Flipbook> Flipbook::load (const juce::File& file, bool* damaged)
{
    if (damaged != nullptr)
        *damaged = false;

    juce::ZipFile zip (file);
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
    book.paper = (std::uint8_t) juce::jlimit (0, numColours, description->getIntAttribute ("paper", white));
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
