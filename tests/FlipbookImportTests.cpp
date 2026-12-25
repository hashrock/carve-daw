// A GIF from anywhere made a flipbook (visual/FlipbookImport.h), and the
// flipbooks of more than twenty colours that come of it: what is kept of the
// GIF, and what the file they are saved in is to builds that know only twenty.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <set>

#include "visual/FlipbookImport.h"
#include "visual/GifDecoder.h"

using carve::visual::Flipbook;
using carve::visual::canvasFor;
using carve::visual::importGif;

namespace
{
using Table = std::vector<juce::Colour>;

struct Frame
{
    std::vector<int> pixels;    // the canvas's, row by row; -1 for clear
    int centiseconds = 10;
    Table table {};             // its own, or empty for the shared one
};

// A GIF as other programs write one, though not as small: its LZW is codes of
// single pixels, started over before they get a bit longer.
juce::MemoryBlock gifOf (int width, int height, const Table& shared, const std::vector<Frame>& frames)
{
    juce::MemoryOutputStream out;
    const auto writeTable = [&out] (const Table& table)
    {
        for (size_t i = 0; i < 256; ++i)
        {
            const auto c = i < table.size() ? table[i] : juce::Colours::black;
            const std::uint8_t rgb[] { c.getRed(), c.getGreen(), c.getBlue() };
            out.write (rgb, 3);
        }
    };

    out.write ("GIF89a", 6);
    out.writeShort ((short) width);
    out.writeShort ((short) height);
    out.writeByte ((char) 0xf7);
    out.writeByte (0);
    out.writeByte (0);
    writeTable (shared);

    for (const auto& frame : frames)
    {
        // Clear is an index nothing painted uses.
        std::set<int> used (frame.pixels.begin(), frame.pixels.end());
        int clear = 0;

        while (used.count (clear) > 0)
            ++clear;

        const bool hasClear = used.count (-1) > 0;
        const std::uint8_t control[] { 0x21, 0xf9, 4, (std::uint8_t) (hasClear ? 9 : 8) };
        out.write (control, sizeof (control));
        out.writeShort ((short) frame.centiseconds);
        out.writeByte ((char) (hasClear ? clear : 0));
        out.writeByte (0);

        out.writeByte (0x2c);
        out.writeShort (0);
        out.writeShort (0);
        out.writeShort ((short) width);
        out.writeShort ((short) height);
        out.writeByte ((char) (frame.table.empty() ? 0 : 0x87));

        if (! frame.table.empty())
            writeTable (frame.table);

        std::vector<std::uint8_t> packed;
        std::uint32_t bits = 0;
        int numBits = 0;
        const auto emit = [&] (int code)
        {
            bits |= (std::uint32_t) code << numBits;

            for (numBits += 9; numBits >= 8; numBits -= 8, bits >>= 8)
                packed.push_back ((std::uint8_t) (bits & 0xff));
        };

        for (size_t i = 0; i < frame.pixels.size(); ++i)
        {
            if (i % 200 == 0)
                emit (256);

            emit (frame.pixels[i] < 0 ? clear : frame.pixels[i]);
        }

        emit (257);
        packed.push_back ((std::uint8_t) (bits & 0xff));

        out.writeByte (8);

        for (size_t at = 0; at < packed.size();)
        {
            const auto run = std::min<size_t> (255, packed.size() - at);
            out.writeByte ((char) run);
            out.write (packed.data() + at, run);
            at += run;
        }

        out.writeByte (0);
    }

    out.writeByte (0x3b);
    return out.getMemoryBlock();
}

// `count` colours, no two alike, far apart.
Table coloursOf (int count, int seed = 0)
{
    Table table;

    for (int i = 0; i < count; ++i)
    {
        const auto n = (std::uint32_t) (i + 1 + seed * 1000) * 2654435761u;
        table.push_back (juce::Colour (0xff000000u | (n >> 8)));
    }

    return table;
}

std::optional<carve::visual::FlipbookImport> imported (const juce::MemoryBlock& gif)
{
    return importGif (gif.getData(), gif.getSize());
}

bool samePixels (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds())
        return false;

    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
            if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                return false;

    return true;
}

// Saved, what any viewer shows of it is what the flipbook shows, and what
// opens again is the same drawing.
void checkFile (const Flipbook& book)
{
    const auto gif = book.toGif (0.1);
    const auto shown = carve::visual::decodeGif (gif.getData(), gif.getSize(), 640, 360);
    bool damaged = false;
    const auto again = Flipbook::fromGif (gif.getData(), gif.getSize(), &damaged);
    REQUIRE (again);
    CHECK (! damaged);
    CHECK (again->getPalette() == book.getPalette());
    REQUIRE (again->getNumFrames() == book.getNumFrames());
    REQUIRE ((int) shown.frames.size() == book.getNumFrames());

    for (int f = 0; f < book.getNumFrames(); ++f)
    {
        CHECK (samePixels (shown.frames[(size_t) f], book.render (f)));
        CHECK (samePixels (again->render (f), book.render (f)));
    }
}

std::vector<int> ramp (int count, int first = 0)
{
    std::vector<int> pixels;

    for (int i = 0; i < count; ++i)
        pixels.push_back (first + i);

    return pixels;
}
} // namespace

TEST_CASE ("A GIF of 256 colours keeps every one of them", "[flipbook][gifimport]")
{
    // The most a table holds and none of it clear, 16 x 16: with the space
    // around it, 257 things a pixel can be.
    const auto colours = coloursOf (256);
    const auto result = imported (gifOf (16, 16, colours, { { ramp (256) } }));
    REQUIRE (result);
    CHECK (result->numColours == 256);
    CHECK (! result->coloursReduced);
    CHECK (result->book.getPalette() == colours);   // in the GIF's own order

    // 22 times as big fits, in the middle, each pixel a square.
    const auto image = result->book.render (0);
    const int left = (640 - 352) / 2, top = (360 - 352) / 2;

    for (int i = 0; i < 256; ++i)
    {
        const int x = left + (i % 16) * 22, y = top + (i / 16) * 22;
        CHECK (image.getPixelAt (x, y) == colours[(size_t) i]);
        CHECK (image.getPixelAt (x + 21, y + 21) == colours[(size_t) i]);
    }

    CHECK (image.getPixelAt (left - 1, 180).getAlpha() == 0);
    CHECK (image.getPixelAt (left + 352, 180).getAlpha() == 0);
    checkFile (result->book);

    // Drawn on, it is still all there.
    auto book = result->book;
    Flipbook::Brush brush;
    brush.colour = 256;
    book.drawLine (0, 0, { 0, 0 }, { 50, 0 }, brush);
    CHECK (book.render (0).getPixelAt (20, 0) == colours[255]);
    CHECK (book.render (0).getPixelAt (left, top) == colours[0]);

    // Over paper there is one colour more than any GIF can show at once. The
    // drawing has them all even so.
    book.setHasPaper (true);
    const auto gif = book.toGif (0.1);
    const auto again = Flipbook::fromGif (gif.getData(), gif.getSize());
    REQUIRE (again);
    CHECK (samePixels (again->render (0), book.render (0)));
    CHECK (carve::visual::decodeGif (gif.getData(), gif.getSize(), 640, 360).frames.size() == 1);
}

TEST_CASE ("Frames with a table each keep their colours while they fit together", "[flipbook][gifimport]")
{
    const auto first = coloursOf (100, 1), second = coloursOf (100, 2);
    auto pixels = ramp (100);
    pixels[7] = -1;
    const auto result = imported (gifOf (10, 10, {}, { { pixels, 10, first }, { pixels, 10, second } }));
    REQUIRE (result);
    CHECK (result->numColours == 198);
    CHECK (! result->coloursReduced);

    const auto a = result->book.render (0), b = result->book.render (1);
    const int left = (640 - 360) / 2;
    CHECK (a.getPixelAt (left, 0) == first[0]);
    CHECK (b.getPixelAt (left, 0) == second[0]);
    CHECK (b.getPixelAt (left + 359, 359) == second[99]);
    CHECK (a.getPixelAt (left + 7 * 36 + 5, 5).getAlpha() == 0);   // clear stays clear
    CHECK (b.getPixelAt (left + 7 * 36 + 5, 5).getAlpha() == 0);
    checkFile (result->book);
}

TEST_CASE ("A GIF of more colours than fit is brought down to those nearest", "[flipbook][gifimport]")
{
    // Two frames of 256 greens and 256 reds: no colour far from its own.
    Table greens, reds;

    for (int i = 0; i < 256; ++i)
    {
        greens.push_back (juce::Colour ((juce::uint8) 0, (juce::uint8) i, (juce::uint8) 30));
        reds.push_back (juce::Colour ((juce::uint8) i, (juce::uint8) 0, (juce::uint8) 90));
    }

    const auto result = imported (gifOf (16, 16, {}, { { ramp (256), 10, greens }, { ramp (256), 10, reds } }));
    REQUIRE (result);
    CHECK (result->numColours == 512);
    CHECK (result->coloursReduced);
    CHECK (result->book.getNumColours() <= 256);

    for (int f = 0; f < 2; ++f)
    {
        const auto image = result->book.render (f);

        for (int i = 0; i < 256; ++i)
        {
            const auto was = (f == 0 ? greens : reds)[(size_t) i];
            const auto is = image.getPixelAt (144 + (i % 16) * 22, 4 + (i / 16) * 22);
            CHECK (std::abs (was.getRed() - is.getRed()) + std::abs (was.getGreen() - is.getGreen())
                    + std::abs (was.getBlue() - is.getBlue()) <= 12);
        }
    }

    checkFile (result->book);
}

TEST_CASE ("A GIF of a few colours becomes a flipbook any build can open", "[flipbook][gifimport]")
{
    const auto colours = coloursOf (4);
    const auto result = imported (gifOf (2, 2, colours, { { { 0, 1, 2, 3 } } }));
    REQUIRE (result);
    const auto& book = result->book;

    // Its own colours, then the default ones, to draw on with.
    REQUIRE (book.getNumColours() == Flipbook::numDefaultColours);
    CHECK (book.getColour (4) == colours[3]);
    CHECK (book.getColour (5) == Flipbook::getDefaultColour (1));
    checkFile (book);

    const auto small = book.toGif (0.1), large = Flipbook (coloursOf (21)).toGif (0.1);
    const auto holds = [] (const juce::MemoryBlock& gif, const char* name)
    {
        const auto* data = static_cast<const char*> (gif.getData());
        return std::search (data, data + gif.getSize(), name, name + std::strlen (name)) != data + gif.getSize();
    };

    CHECK (holds (small, "CARVEFLP1.0"));

    // Of twenty-one: not under the name they look for, or they would open it,
    // drop the colours they have not got, and save that.
    CHECK (! holds (large, "CARVEFLP1.0"));
    CHECK (holds (large, "CARVEFLP2.0"));
    CHECK (Flipbook::isFlipbookData (large.getData(), large.getSize()));
}

TEST_CASE ("A GIF bigger than the canvas is made to fit it", "[flipbook][gifimport]")
{
    // Green with a red line across every fourth row, the first: picking one
    // pixel in four would make it all red.
    constexpr int w = 1280, h = 1440;
    std::vector<int> pixels ((size_t) (w * h), 0);

    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (y % 4 != 0)
                pixels[(size_t) (y * w + x)] = 1;

    const auto result = imported (gifOf (w, h, { juce::Colours::red, juce::Colours::lime }, { { pixels } }));
    REQUIRE (result);
    const auto image = result->book.render (0);

    // A quarter of the size, 320 x 360.
    CHECK (image.getPixelAt (159, 100).getAlpha() == 0);
    CHECK (image.getPixelAt (160, 0) == juce::Colours::lime);
    CHECK (image.getPixelAt (479, 359) == juce::Colours::lime);
    CHECK (image.getPixelAt (480, 100).getAlpha() == 0);
    CHECK (result->numColours == 2);
}

TEST_CASE ("A GIF's frames are played at one speed, the long ones repeated", "[flipbook][gifimport]")
{
    const auto timed = [] (const std::vector<int>& centiseconds)
    {
        std::vector<Frame> frames;

        for (size_t i = 0; i < centiseconds.size(); ++i)
            frames.push_back ({ { (int) (i % 200) }, centiseconds[i] });

        auto result = imported (gifOf (1, 1, coloursOf (200), frames));
        REQUIRE (result);
        return std::pair (result->book.getNumFrames(), result->book.getFrameRate().value_or (0));
    };

    CHECK (timed ({ 10, 10, 10 }) == std::pair (3, 10));
    CHECK (timed ({ 8, 9, 8 }) == std::pair (3, 12));       // twelve a second, as saved here
    CHECK (timed ({ 4, 4, 4, 4 }) == std::pair (4, 25));
    CHECK (timed ({ 0, 0 }) == std::pair (2, 10));          // as browsers play no time at all
    CHECK (timed ({ 10, 50, 10 }) == std::pair (7, 10));
    CHECK (timed ({ 200, 200 }) == std::pair (4, 1));       // a second a frame is the slowest

    // Repeated in full the first would be too many: near enough instead.
    std::vector<int> long1 (500, 100);
    long1.front() = 2;
    CHECK (timed (long1) == std::pair (500, 1));
}

TEST_CASE ("A repeated picture is one cell", "[flipbook][gifimport]")
{
    const auto result = imported (gifOf (1, 1, coloursOf (3), { { { 0 }, 10 }, { { 1 }, 30 }, { { 1 }, 10 } }));
    REQUIRE (result);
    const auto& cells = result->book.getLayer (0).cells;
    REQUIRE (cells.size() == 5);
    CHECK (result->book.getNumLayers() == 1);
    CHECK (cells[0] != cells[1]);
    CHECK (cells[1] == cells[3]);
    CHECK (cells[1] == cells[4]);
}

TEST_CASE ("A GIF longer than a flipbook is cut, and says by how much", "[flipbook][gifimport]")
{
    const auto result = imported (gifOf (1, 1, coloursOf (2), std::vector<Frame> (1010, Frame { { 1 }, 5 })));
    REQUIRE (result);
    CHECK (result->book.getNumFrames() == Flipbook::maxFrames);
    CHECK (result->framesLeftOut == 11);
}

TEST_CASE ("What is no GIF is not imported, and one can be stopped", "[flipbook][gifimport]")
{
    CHECK (! importGif ("not a gif at all", 16));
    CHECK (! importGif (nullptr, 0));

    const auto gif = gifOf (2, 2, coloursOf (4), { { { 0, 1, 2, 3 } }, { { 3, 2, 1, 0 } } });
    CHECK (! importGif (gif.getData(), 40));

    for (int stopAt = 0; stopAt < 5; ++stopAt)
    {
        int asked = 0;
        CHECK (! importGif (gif.getData(), gif.getSize(), [&] (double) { return asked++ < stopAt; }));
    }

    // Nothing in it but clear: a flipbook with nothing on it.
    const auto empty = imported (gifOf (2, 2, {}, { { { -1, -1, -1, -1 } } }));
    REQUIRE (empty);
    CHECK (empty->book.isFrameEmpty (0));
}

TEST_CASE ("Pixels from another palette take the nearest colours of this one", "[flipbook]")
{
    auto theirs = coloursOf (60);
    theirs[40] = juce::Colour (0xffe5383a);   // the default red, all but a shade
    const Flipbook from (theirs);
    const Flipbook to;

    const auto indices = to.matchPalette (from.getPalette());
    REQUIRE (indices.size() == 61);
    CHECK (indices[0] == Flipbook::clear);
    CHECK (indices[41] == 5);

    std::vector<Flipbook::Index> pixels (640 * 360, 0);
    pixels[3] = 41;
    const auto cell = Flipbook::recoloured (std::make_shared<const Flipbook::Pixels> (pixels), indices);
    CHECK ((*cell)[3] == 5);
    CHECK ((*cell)[4] == 0);

    // The same palette changes nothing.
    const auto same = to.matchPalette (to.getPalette());

    for (size_t i = 0; i < same.size(); ++i)
        CHECK (same[i] == i);
}

TEST_CASE ("The canvas for a GIF is the song's, unless the GIF is a frame of the other shape", "[flipbook][upright]")
{
    using Shape = Flipbook::Shape;

    for (const auto wanted : { Shape::landscape, Shape::portrait })
    {
        CHECK (canvasFor (640, 360, wanted) == Shape::landscape);
        CHECK (canvasFor (1000, 100, wanted) == Shape::landscape);
        CHECK (canvasFor (720, 1280, wanted) == Shape::portrait);
        CHECK (canvasFor (64, 64, wanted) == wanted);
        CHECK (canvasFor (400, 300, wanted) == wanted);
        CHECK (canvasFor (300, 400, wanted) == wanted);
    }

    // And drawn on it, in the middle.
    Flipbook across;
    Flipbook::Brush fill;
    fill.tool = Flipbook::Tool::fill;
    fill.colour = 4;
    across.fill (0, 0, { 0, 0 }, fill);
    across.setPaperColour (juce::Colours::white);
    const auto plain = juce::MemoryBlock (across.toGif (0.1));
    const auto made = importGif (plain.getData(), plain.getSize(), {}, Shape::portrait);
    REQUIRE (made);
    CHECK (made->book.getShape() == Shape::landscape);
    CHECK (made->book.render (0).getPixelAt (639, 359) == Flipbook::getDefaultColour (4));
}
