// A flipbook: the frames and layers a pad's hand-drawn animation is made of,
// and the file it is kept in. Drawn in the editor, played by the renderer;
// both read only what is here.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "app/FlipbookToolSizes.h"
#include "visual/Flipbook.h"
#include "visual/GifDecoder.h"
#include "visual/MediaCache.h"
#include "visual/VisualRenderer.h"

#include <algorithm>
#include <cstring>

using carve::visual::Flipbook;

namespace
{
Flipbook::Brush pen (std::uint8_t colour, int size = 5)
{
    Flipbook::Brush b;
    b.colour = colour;
    b.size = size;
    return b;
}

juce::Colour pixel (const Flipbook& book, int frame, int x, int y)
{
    return book.render (frame).getPixelAt (x, y);
}
} // namespace

TEST_CASE ("A new flipbook is one empty frame with no paper", "[flipbook]")
{
    Flipbook book;
    CHECK (book.getNumFrames() == 1);
    CHECK (book.getNumLayers() == 1);
    CHECK (book.isFrameEmpty (0));
    CHECK (! book.hasPaper());
    CHECK (pixel (book, 0, 10, 10).getAlpha() == 0);

    // Its paper, once put down, is white unless coloured otherwise.
    book.setHasPaper (true);
    CHECK (pixel (book, 0, 10, 10) == juce::Colours::white);
}

TEST_CASE ("A frame holds pixels only where something is drawn", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.drawLine (0, 1, { 100, 100 }, { 200, 100 }, pen (5));

    CHECK (book.isFrameEmpty (0));
    CHECK (! book.isFrameEmpty (1));
    CHECK (book.getLayer (0).cells[0] == nullptr);
    CHECK (pixel (book, 1, 150, 100) == Flipbook::getDefaultColour (5));

    SECTION ("erasing everything leaves no pixels behind")
    {
        auto eraser = pen (0, 10);
        eraser.tool = Flipbook::Tool::eraser;
        book.drawLine (0, 1, { 90, 100 }, { 210, 100 }, eraser);
        CHECK (book.isFrameEmpty (1));
    }
}

TEST_CASE ("A fast stroke leaves no gaps", "[flipbook]")
{
    Flipbook book;
    book.drawLine (0, 0, { 0, 0 }, { 300, 200 }, pen (1, 2));

    for (int x = 0; x <= 300; x += 3)
        CHECK (pixel (book, 0, x, x * 2 / 3) == Flipbook::getDefaultColour (1));
}

TEST_CASE ("Layers stack bottom up, and a hidden one is not drawn", "[flipbook]")
{
    Flipbook book;
    book.insertLayer (1);
    book.drawLine (0, 0, { 50, 50 }, { 50, 50 }, pen (5));
    book.drawLine (1, 0, { 50, 50 }, { 50, 50 }, pen (12));

    CHECK (pixel (book, 0, 50, 50) == Flipbook::getDefaultColour (12));

    book.setLayerVisible (1, false);
    CHECK (pixel (book, 0, 50, 50) == Flipbook::getDefaultColour (5));

    book.setLayerVisible (1, true);
    book.moveLayer (1, 0);
    CHECK (pixel (book, 0, 50, 50) == Flipbook::getDefaultColour (5));
}

TEST_CASE ("Layers stop at eight", "[flipbook]")
{
    Flipbook book;

    for (int i = 0; i < 20; ++i)
        book.insertLayer (0);

    CHECK (book.getNumLayers() == Flipbook::maxLayers);
    CHECK (! book.canAddLayer());
}

TEST_CASE ("A fill stops at the edge of what it fills, on its own layer", "[flipbook]")
{
    Flipbook book;
    book.setHasPaper (true);

    // A closed box on layer 0.
    book.drawLine (0, 0, { 100, 100 }, { 200, 100 }, pen (1, 2));
    book.drawLine (0, 0, { 200, 100 }, { 200, 200 }, pen (1, 2));
    book.drawLine (0, 0, { 200, 200 }, { 100, 200 }, pen (1, 2));
    book.drawLine (0, 0, { 100, 200 }, { 100, 100 }, pen (1, 2));

    auto bucket = pen (7);
    bucket.tool = Flipbook::Tool::fill;
    book.fill (0, 0, { 150, 150 }, bucket);

    CHECK (pixel (book, 0, 150, 150) == Flipbook::getDefaultColour (7));
    CHECK (pixel (book, 0, 300, 300) == juce::Colours::white);

    SECTION ("a toned fill covers the whole area in its pattern")
    {
        Flipbook other;
        other.setHasPaper (true);
        auto toned = bucket;
        toned.tone = Flipbook::Tone::dots50;
        other.fill (0, 0, { 10, 10 }, toned);
        const auto image = other.render (0);
        int wrong = 0;

        for (int y = 0; y < Flipbook::shortSide; ++y)
            for (int x = 0; x < Flipbook::longSide; ++x)
                wrong += image.getPixelAt (x, y)
                         != (Flipbook::toneCovers (toned.tone, x, y) ? Flipbook::getDefaultColour (7) : juce::Colours::white);

        CHECK (wrong == 0);
    }
}

TEST_CASE ("A tone is a coarse screen of dots, fixed to the canvas", "[flipbook]")
{
    using Tone = Flipbook::Tone;
    constexpr int tile = 12;
    const Tone dots[] { Tone::dots10, Tone::dots25, Tone::dots50, Tone::dots75 };

    auto painted = [] (Tone tone, int x0, int y0, int w, int h)
    {
        int n = 0;

        for (int y = y0; y < y0 + h; ++y)
            for (int x = x0; x < x0 + w; ++x)
                n += Flipbook::toneCovers (tone, x, y) ? 1 : 0;

        return n;
    };

    SECTION ("each covers about what it says")
    {
        CHECK (painted (Tone::solid, 0, 0, tile, tile) == 144);
        CHECK (painted (Tone::dots10, 0, 0, tile, tile) == 14);   // 9.7%
        CHECK (painted (Tone::dots25, 0, 0, tile, tile) == 36);
        CHECK (painted (Tone::dots50, 0, 0, tile, tile) == 72);
        CHECK (painted (Tone::dots75, 0, 0, tile, tile) == 108);
    }

    SECTION ("a darker tone paints everything a lighter one does")
    {
        for (size_t i = 1; i < std::size (dots); ++i)
            for (int y = 0; y < tile; ++y)
                for (int x = 0; x < tile; ++x)
                    if (Flipbook::toneCovers (dots[i - 1], x, y))
                        CHECK (Flipbook::toneCovers (dots[i], x, y));
    }

    SECTION ("the pattern repeats every 12 pixels, off the canvas's edge too")
    {
        for (const auto tone : dots)
            for (int y = 0; y < tile; ++y)
                for (int x = 0; x < tile; ++x)
                {
                    const auto here = Flipbook::toneCovers (tone, x, y);
                    CHECK (Flipbook::toneCovers (tone, x + tile * 7, y + tile * 3) == here);
                    CHECK (Flipbook::toneCovers (tone, x - tile, y - tile * 2) == here);
                }
    }

    SECTION ("the tile's two dots are the same size")
    {
        // One dot centred on the tile's corners, the other on its centre: on
        // a 45 degree grid each takes the same diamond of the tile.
        for (const auto tone : { Tone::dots10, Tone::dots25 })
            CHECK (painted (tone, 3, 3, 6, 6) * 2 == painted (tone, 0, 0, tile, tile));
    }

    SECTION ("dots wide enough to survive a quarter: never a 1-pixel checker")
    {
        // The old 50% dither was every other pixel; this one keeps runs.
        int runs = 0;

        for (int x = 1; x < tile; ++x)
            runs += Flipbook::toneCovers (Tone::dots50, x, 0) == Flipbook::toneCovers (Tone::dots50, x - 1, 0);

        CHECK (runs > tile / 2);
    }

    SECTION ("two strokes in one tone meet without a seam")
    {
        auto brush = pen (1, 10);
        brush.tone = Tone::dots25;

        Flipbook once, twice;
        once.drawLine (0, 0, { 100, 100 }, { 300, 100 }, brush);
        twice.drawLine (0, 0, { 100, 100 }, { 200, 100 }, brush);
        twice.drawLine (0, 0, { 200, 100 }, { 300, 100 }, brush);
        twice.drawLine (0, 0, { 100, 100 }, { 300, 100 }, brush);

        CHECK (*once.getLayer (0).cells[0] == *twice.getLayer (0).cells[0]);
    }
}

TEST_CASE ("Copies share their pixels until one is drawn on", "[flipbook]")
{
    Flipbook book;
    book.setHasPaper (true);
    book.drawLine (0, 0, { 10, 10 }, { 20, 20 }, pen (3));
    const auto before = book;

    book.insertFrameCopy (1, 0);
    CHECK (book.getLayer (0).cells[1] == book.getLayer (0).cells[0]);

    book.drawLine (0, 1, { 300, 300 }, { 310, 300 }, pen (3));
    CHECK (book.getLayer (0).cells[1] != book.getLayer (0).cells[0]);

    // The copy taken before -- an undo step -- is untouched.
    CHECK (before.getNumFrames() == 1);
    CHECK (pixel (before, 0, 305, 300) == juce::Colours::white);
}

TEST_CASE ("The last frame and layer are emptied, not removed", "[flipbook]")
{
    Flipbook book;
    book.drawLine (0, 0, { 10, 10 }, { 20, 20 }, pen (3));
    book.removeFrame (0);
    CHECK (book.getNumFrames() == 1);
    CHECK (book.isFrameEmpty (0));

    book.drawLine (0, 0, { 10, 10 }, { 20, 20 }, pen (3));
    book.removeLayer (0);
    CHECK (book.getNumLayers() == 1);
    CHECK (book.isFrameEmpty (0));
}

TEST_CASE ("A flipbook comes back from its file as it was saved", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.insertFrame (2);
    book.insertLayer (1);
    book.setLayerVisible (0, false);
    book.drawLine (1, 2, { 5, 5 }, { 600, 300 }, pen (14, 10));

    const juce::TemporaryFile temp (Flipbook::fileExtension);
    REQUIRE (book.save (temp.getFile()));

    const auto loaded = Flipbook::load (temp.getFile());
    REQUIRE (loaded);
    CHECK (loaded->getNumFrames() == 3);
    CHECK (loaded->getNumLayers() == 2);
    CHECK (! loaded->getLayer (0).visible);
    CHECK (! loaded->hasPaper());
    CHECK (loaded->isFrameEmpty (0));
    CHECK (loaded->isFrameEmpty (1));
    CHECK (pixel (*loaded, 2, 300, 152) == pixel (book, 2, 300, 152));
    CHECK (pixel (*loaded, 2, 300, 152) == Flipbook::getDefaultColour (14));

    // Empty frames cost nothing on disk.
    CHECK (temp.getFile().getSize() < 20000);
}

TEST_CASE ("A file that is not a flipbook is not read as one", "[flipbook]")
{
    const juce::TemporaryFile temp (Flipbook::fileExtension);
    temp.getFile().replaceWithText ("not a gif");
    CHECK (! Flipbook::load (temp.getFile()));
    CHECK (! Flipbook::isFlipbookFile (temp.getFile()));

    // Nor is a GIF of the same pictures with the drawing taken out, which is
    // what another app saving it again leaves.
    Flipbook book;
    const auto gif = book.toGif (0.1);
    const auto* bytes = static_cast<const char*> (gif.getData());
    const auto at = juce::String (juce::CharPointer_ASCII ("CARVEFLP"));
    juce::MemoryBlock other (gif);   // NOLINT(performance-unnecessary-copy-initialization): written through getData() below
    for (size_t i = 0; i + 8 < other.getSize(); ++i)
        if (std::memcmp (bytes + i, "CARVEFLP", 8) == 0)
            static_cast<char*> (other.getData())[i] = 'X';
    juce::ignoreUnused (at);
    CHECK (! Flipbook::isFlipbookData (other.getData(), other.getSize()));
    CHECK (! Flipbook::fromGif (other.getData(), other.getSize()));
}

namespace
{
// A flipbook's drawing written by hand: its description, and cells as given.
juce::MemoryBlock writeArchive (const juce::String& description,
                                const std::vector<std::pair<juce::String, juce::MemoryBlock>>& cells)
{
    juce::ZipFile::Builder zip;
    const auto now = juce::Time::getCurrentTime();
    zip.addEntry (std::make_unique<juce::MemoryInputStream> (description.toRawUTF8(), description.getNumBytesAsUTF8(), true),
                  9, "flipbook.xml", now);

    for (const auto& [path, data] : cells)
        zip.addEntry (std::make_unique<juce::MemoryInputStream> (data, true), 9, path, now);

    juce::MemoryOutputStream out;
    zip.writeToStream (out, nullptr);
    return out.getMemoryBlock();
}
} // namespace

TEST_CASE ("A flipbook from a newer version is not read", "[flipbook]")
{
    CHECK (! Flipbook::fromArchive (
        writeArchive ("<FLIPBOOK version=\"3\" width=\"640\" height=\"360\" frames=\"1\"><LAYER/></FLIPBOOK>", {})));
}

TEST_CASE ("A cell that cannot be read marks the flipbook damaged", "[flipbook]")
{
    const juce::String description ("<FLIPBOOK version=\"1\" width=\"640\" height=\"360\" frames=\"2\"><LAYER/></FLIPBOOK>");

    SECTION ("a cell cut short")
    {
        bool damaged = false;
        const auto book = Flipbook::fromArchive (writeArchive (description, { { "cells/L0F1", juce::MemoryBlock (100, true) } }),
                                                 &damaged);
        REQUIRE (book);
        CHECK (damaged);
    }

    SECTION ("cells not in the file are simply empty")
    {
        bool damaged = true;
        const auto book = Flipbook::fromArchive (writeArchive (description, {}), &damaged);
        REQUIRE (book);
        CHECK (! damaged);
        CHECK (book->getNumFrames() == 2);
    }
}

TEST_CASE ("A flipbook's file is a GIF that shows what was drawn", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.insertFrame (2);
    book.drawLine (0, 0, { 10, 10 }, { 630, 350 }, pen (5, 10));
    book.drawLine (0, 2, { 10, 350 }, { 630, 10 }, pen (12, 5));

    // Long enough that the LZW table fills and starts over.
    for (int y = 0; y < 360; y += 3)
        book.drawLine (0, 1, { 0, y }, { 639, (y * 7) % 360 }, pen ((std::uint8_t) (1 + y % 20), 2));

    const auto gif = book.toGif (1.0 / 12.0);
    CHECK (Flipbook::isFlipbookData (gif.getData(), gif.getSize()));

    const auto decoded = carve::visual::decodeGif (gif.getData(), gif.getSize(), 640, 360);
    REQUIRE (decoded.frames.size() == 3);

    for (int frame = 0; frame < 3; ++frame)
    {
        const auto expected = book.render (frame);
        const auto& got = decoded.frames[(size_t) frame];
        REQUIRE (got.getWidth() == 640);
        REQUIRE (got.getHeight() == 360);

        int wrong = 0;
        for (int y = 0; y < 360; ++y)
            for (int x = 0; x < 640; ++x)
            {
                const auto a = expected.getPixelAt (x, y), b = got.getPixelAt (x, y);
                if (a.getAlpha() == 0 ? b.getAlpha() != 0 : a.getARGB() != b.getARGB())
                    ++wrong;
            }
        CHECK (wrong == 0);
    }

    // Twelve a second in hundredths: 8s and 9s that add up.
    double total = 0.0;
    for (auto d : decoded.delaysSeconds)
        total += d;
    CHECK (std::abs (total - 0.25) < 0.011);

    // And it reads back as the drawing.
    const auto again = Flipbook::fromGif (gif.getData(), gif.getSize());
    REQUIRE (again);
    CHECK (again->getNumFrames() == 3);
    CHECK (pixel (*again, 1, 0, 0) == pixel (book, 1, 0, 0));
}

namespace
{
// Which frame of `book` each mark is on: frame f carries a dot at (f * 10, 0)
// on layer 0, so the order of the frames can be read back from the pixels.
void markFrames (Flipbook& book)
{
    for (int f = 0; f < book.getNumFrames(); ++f)
        book.drawLine (0, f, { f * 10 + 5, 5 }, { f * 10 + 5, 5 }, pen (1, 2));
}

int markOn (const Flipbook& book, int frame)
{
    for (int f = 0; f < book.getNumFrames(); ++f)
        if (pixel (book, frame, f * 10 + 5, 5).getAlpha() != 0)
            return f;

    return -1;
}

Flipbook saveAndLoad (const Flipbook& book)
{
    const juce::TemporaryFile temp (Flipbook::fileExtension);
    REQUIRE (book.save (temp.getFile()));
    auto loaded = Flipbook::load (temp.getFile());
    REQUIRE (loaded);
    return std::move (*loaded);
}
} // namespace

TEST_CASE ("A frame moved takes its place, the rest closing up behind it", "[flipbook]")
{
    Flipbook book;
    book.insertLayer (1);

    for (int f = 1; f < 5; ++f)
        book.insertFrame (f);

    markFrames (book);

    // On every layer alike: a mark on layer 1 travels with the frame.
    book.drawLine (1, 3, { 300, 300 }, { 310, 300 }, pen (12));

    book.moveFrame (3, 0);
    CHECK (markOn (book, 0) == 3);
    CHECK (markOn (book, 1) == 0);
    CHECK (markOn (book, 2) == 1);
    CHECK (markOn (book, 3) == 2);
    CHECK (markOn (book, 4) == 4);
    CHECK (pixel (book, 0, 305, 300) == Flipbook::getDefaultColour (12));

    book.moveFrame (0, 4);
    CHECK (markOn (book, 4) == 3);
    CHECK (markOn (book, 0) == 0);

    // Out of range, or onto itself: nothing.
    const auto before = book;
    book.moveFrame (2, 2);
    book.moveFrame (-1, 2);
    book.moveFrame (1, 5);

    for (int f = 0; f < 5; ++f)
        CHECK (markOn (book, f) == markOn (before, f));

    SECTION ("and is saved in its new place")
    {
        const auto loaded = saveAndLoad (book);

        for (int f = 0; f < 5; ++f)
            CHECK (markOn (loaded, f) == markOn (book, f));
    }
}

TEST_CASE ("A layer moved keeps its pixels and whether it is seen", "[flipbook]")
{
    Flipbook book;
    book.insertLayer (1);
    book.insertLayer (2);
    book.drawLine (0, 0, { 50, 50 }, { 50, 50 }, pen (5));
    book.drawLine (2, 0, { 50, 50 }, { 50, 50 }, pen (12));
    book.drawLine (1, 0, { 100, 100 }, { 100, 100 }, pen (7));
    book.setLayerVisible (1, false);

    // The bottom layer to the top: it now covers the one that covered it.
    book.moveLayer (0, 2);
    CHECK (pixel (book, 0, 50, 50) == Flipbook::getDefaultColour (5));
    CHECK (! book.getLayer (0).visible);
    CHECK (pixel (book, 0, 100, 100).getAlpha() == 0);

    const auto loaded = saveAndLoad (book);
    CHECK (pixel (loaded, 0, 50, 50) == Flipbook::getDefaultColour (5));
    CHECK (! loaded.getLayer (0).visible);
    CHECK (loaded.getLayer (1).visible);
    CHECK (loaded.getLayer (2).visible);

    auto shown = loaded;
    shown.setLayerVisible (0, true);
    CHECK (pixel (shown, 0, 100, 100) == Flipbook::getDefaultColour (7));
}

TEST_CASE ("A palette colour changed changes what was drawn in it", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.drawLine (0, 0, { 10, 10 }, { 10, 10 }, pen (5));
    book.drawLine (0, 1, { 20, 20 }, { 20, 20 }, pen (5));
    book.drawLine (0, 1, { 30, 30 }, { 30, 30 }, pen (6));

    const juce::Colour teal (0xff107080);
    const auto before = book;
    book.setColour (5, teal);
    CHECK (book.getColour (5) == teal);
    CHECK (pixel (book, 0, 10, 10) == teal);
    CHECK (pixel (book, 1, 20, 20) == teal);
    CHECK (pixel (book, 1, 30, 30) == Flipbook::getDefaultColour (6));

    // Always solid; and index 0 (no paint) and past the end are not colours.
    book.setColour (6, juce::Colour (0x40ff0000));
    CHECK (book.getColour (6) == juce::Colour (0xffff0000));
    book.setColour (0, teal);
    book.setColour (Flipbook::numDefaultColours + 1, teal);
    CHECK (book.getColour (0).getAlpha() == 0);

    // A copy taken before (an undo step) keeps the colours it had.
    CHECK (pixel (before, 0, 10, 10) == Flipbook::getDefaultColour (5));

    SECTION ("and is saved, in the drawing and in the GIF's pictures")
    {
        const auto loaded = saveAndLoad (book);
        CHECK (loaded.getColour (5) == teal);
        CHECK (loaded.getColour (6) == juce::Colour (0xffff0000));

        for (std::uint8_t i = 7; i <= Flipbook::numDefaultColours; ++i)
            CHECK (loaded.getColour (i) == Flipbook::getDefaultColour (i));

        const auto gif = book.toGif (0.1);
        const auto decoded = carve::visual::decodeGif (gif.getData(), gif.getSize(), 640, 360);
        REQUIRE (decoded.frames.size() == 2);
        CHECK (decoded.frames[1].getPixelAt (20, 20) == teal);
    }
}

TEST_CASE ("The paper has a colour of its own, kept while there is none", "[flipbook]")
{
    Flipbook book;
    book.drawLine (0, 0, { 10, 10 }, { 10, 10 }, pen (5));

    const juce::Colour cream (0xfff5ecd6);
    book.setPaperColour (cream);
    CHECK (pixel (book, 0, 300, 300).getAlpha() == 0);

    book.setHasPaper (true);
    CHECK (pixel (book, 0, 300, 300) == cream);
    CHECK (pixel (book, 0, 10, 10) == Flipbook::getDefaultColour (5));

    // Not a palette colour: changing the palette leaves it be.
    book.setColour (4, juce::Colours::black);
    CHECK (pixel (book, 0, 300, 300) == cream);

    book.setHasPaper (false);
    CHECK (book.getPaperColour() == cream);

    SECTION ("saved on and off")
    {
        auto off = saveAndLoad (book);
        CHECK (! off.hasPaper());
        CHECK (off.getPaperColour() == cream);

        book.setHasPaper (true);
        const auto on = saveAndLoad (book);
        CHECK (on.hasPaper());
        CHECK (pixel (on, 0, 300, 300) == cream);

        // The GIF shows it too.
        const auto gif = book.toGif (0.1);
        const auto decoded = carve::visual::decodeGif (gif.getData(), gif.getSize(), 640, 360);
        REQUIRE (decoded.frames.size() == 1);
        CHECK (decoded.frames[0].getPixelAt (300, 300) == cream);
    }
}

TEST_CASE ("A flipbook saved before the paper had its own colour looks as it did", "[flipbook]")
{
    // What those builds wrote: the paper as an index into the fixed palette,
    // 0 for none, and white when the attribute is missing altogether.
    const auto read = [] (const juce::String& paperAttribute)
    {
        const auto book = Flipbook::fromArchive (writeArchive (
            "<FLIPBOOK version=\"1\" width=\"640\" height=\"360\" frames=\"1\"" + paperAttribute + "><LAYER/></FLIPBOOK>", {}));
        REQUIRE (book);
        return *book;
    };

    const auto white = read ("");
    CHECK (white.hasPaper());
    CHECK (pixel (white, 0, 10, 10) == juce::Colours::white);

    const auto none = read (" paper=\"0\"");
    CHECK (! none.hasPaper());
    CHECK (pixel (none, 0, 10, 10).getAlpha() == 0);

    const auto orange = read (" paper=\"6\"");
    CHECK (orange.hasPaper());
    CHECK (pixel (orange, 0, 10, 10) == Flipbook::getDefaultColour (6));

    // And the palette is the one they drew with.
    for (std::uint8_t i = 1; i <= Flipbook::numDefaultColours; ++i)
        CHECK (orange.getColour (i) == Flipbook::getDefaultColour (i));
}

TEST_CASE ("A flipbook tells builds from before the paper colour what paper it has", "[flipbook]")
{
    // They read only the "paper" index: none, or the nearest colour they had.
    const auto paperIndexWritten = [] (const Flipbook& book)
    {
        const auto archive = book.toArchive();
        juce::MemoryInputStream source (archive, false);
        juce::ZipFile zip (source);
        const auto* entry = zip.getEntry ("flipbook.xml");
        REQUIRE (entry != nullptr);
        std::unique_ptr<juce::InputStream> stream (zip.createStreamForEntry (*entry));
        const auto xml = juce::parseXML (stream->readEntireStreamAsString());
        REQUIRE (xml != nullptr);
        return xml->getIntAttribute ("paper", -1);
    };

    Flipbook book;
    CHECK (paperIndexWritten (book) == 0);

    book.setHasPaper (true);
    CHECK (paperIndexWritten (book) == 4);   // white

    book.setPaperColour (juce::Colour (0xfff0d030));
    CHECK (paperIndexWritten (book) == 7);   // the yellow, 0xfff6d32d
}

TEST_CASE ("A rectangle selection is the pixels of the rectangle on the canvas", "[flipbook]")
{
    const auto selection = Flipbook::Selection::rectangle ({ 630, -5, 20, 10 }, Flipbook::Shape::landscape);
    CHECK (selection.area == juce::Rectangle<int> (630, 0, 10, 5));
    CHECK (selection.contains (630, 0));
    CHECK (selection.contains (639, 4));
    CHECK (! selection.contains (629, 0));
    CHECK (! selection.contains (630, 5));

    CHECK (Flipbook::Selection::rectangle ({ 700, 10, 5, 5 }, Flipbook::Shape::landscape).isEmpty());
}

TEST_CASE ("A lasso takes what it goes round and the line it is drawn with", "[flipbook]")
{
    // A right-angled triangle, its right angle at the top left.
    const auto selection = Flipbook::Selection::lasso ({ { 10, 10 }, { 50, 10 }, { 10, 50 } }, Flipbook::Shape::landscape);
    CHECK (selection.area == juce::Rectangle<int> (10, 10, 41, 41));
    CHECK (selection.contains (20, 20));
    CHECK (selection.contains (10, 10));
    CHECK (selection.contains (50, 10));   // on the line
    CHECK (selection.contains (30, 30));   // on the long side
    CHECK (! selection.contains (40, 40));
    CHECK (! selection.contains (49, 49));

    // Too few points to go round anything.
    CHECK (Flipbook::Selection::lasso ({ { 10, 10 }, { 50, 50 } }, Flipbook::Shape::landscape).isEmpty());

    // Its outline is closed: as many edges going one way as the other.
    CHECK (! selection.getOutline().isEmpty());
    CHECK (selection.getOutline().getBounds() == juce::Rectangle<float> (10.0f, 10.0f, 41.0f, 41.0f));
}

TEST_CASE ("A selection is copied, cleared and put down elsewhere", "[flipbook]")
{
    Flipbook book;
    book.insertFrame (1);
    book.insertLayer (1);
    book.drawLine (0, 0, { 20, 20 }, { 29, 20 }, pen (5, 1));   // a line of ten
    book.drawLine (0, 0, { 100, 100 }, { 100, 100 }, pen (6, 1));   // outside the selection

    const auto selection = Flipbook::Selection::rectangle ({ 15, 15, 20, 10 }, Flipbook::Shape::landscape);
    const auto patch = book.copySelection (0, 0, selection);
    CHECK (patch.area == selection.area);
    CHECK (patch.pixels[(size_t) (5 * 20 + 5)] == 5);   // (20, 20)
    CHECK (patch.pixels[0] == Flipbook::clear);

    SECTION ("cut: cleared where selected, nothing else")
    {
        book.clearSelection (0, 0, selection);
        CHECK (pixel (book, 0, 25, 20).getAlpha() == 0);
        CHECK (pixel (book, 0, 100, 100) == Flipbook::getDefaultColour (6));

        // Clearing all that was there leaves no pixels at all.
        book.clearSelection (0, 0, Flipbook::Selection::rectangle ({ 0, 0, 640, 360 }, Flipbook::Shape::landscape));
        CHECK (book.getLayer (0).cells[0] == nullptr);
    }

    SECTION ("pasted onto another frame and layer, at the same size")
    {
        book.pastePatch (1, 1, patch, patch.area.translated (100, 50));
        CHECK (pixel (book, 1, 120, 70) == Flipbook::getDefaultColour (5));
        CHECK (pixel (book, 1, 129, 70) == Flipbook::getDefaultColour (5));
        CHECK (pixel (book, 1, 130, 70).getAlpha() == 0);
        CHECK (book.getLayer (0).cells[1] == nullptr);
    }

    SECTION ("where the patch is clear, what is under it stays")
    {
        book.drawLine (0, 0, { 15, 15 }, { 34, 15 }, pen (7, 1));
        const auto over = Flipbook::Selection::rectangle ({ 15, 20, 20, 1 }, Flipbook::Shape::landscape);
        book.pastePatch (0, 0, book.copySelection (0, 0, over), { 15, 15, 20, 1 });
        CHECK (pixel (book, 0, 16, 15) == Flipbook::getDefaultColour (7));   // clear in the patch
        CHECK (pixel (book, 0, 22, 15) == Flipbook::getDefaultColour (5));
    }

    SECTION ("off the edge, the rest is lost")
    {
        book.pastePatch (0, 1, patch, { 630, 350, 20, 10 });
        CHECK (pixel (book, 1, 635, 355) == Flipbook::getDefaultColour (5));
    }
}

TEST_CASE ("A patch is scaled by its nearest pixels, nothing made up", "[flipbook]")
{
    Flipbook book;

    // A 2x2 checker of two colours.
    book.drawLine (0, 0, { 0, 0 }, { 0, 0 }, pen (1, 1));
    book.drawLine (0, 0, { 1, 1 }, { 1, 1 }, pen (2, 1));
    book.drawLine (0, 0, { 1, 0 }, { 1, 0 }, pen (3, 1));
    book.drawLine (0, 0, { 0, 1 }, { 0, 1 }, pen (4, 1));
    const auto patch = book.copySelection (0, 0, Flipbook::Selection::rectangle ({ 0, 0, 2, 2 }, Flipbook::Shape::landscape));
    REQUIRE (patch.pixels == std::vector<Flipbook::Index> { 1, 3, 4, 2 });

    book.insertFrame (1);

    SECTION ("three times as big: each pixel a 3x3 block")
    {
        book.pastePatch (0, 1, patch, { 100, 100, 6, 6 });

        for (int y = 0; y < 6; ++y)
            for (int x = 0; x < 6; ++x)
            {
                const auto expected = patch.pixels[(size_t) ((y / 3) * 2 + x / 3)];
                CHECK (pixel (book, 1, 100 + x, 100 + y) == Flipbook::getDefaultColour (expected));
            }
    }

    SECTION ("shrunk, only its own colours")
    {
        book.pastePatch (0, 1, patch, { 100, 100, 1, 1 });
        const auto c = pixel (book, 1, 100, 100);
        CHECK ((c == Flipbook::getDefaultColour (1) || c == Flipbook::getDefaultColour (2)
                || c == Flipbook::getDefaultColour (3) || c == Flipbook::getDefaultColour (4)));
    }

    SECTION ("stretched one way only")
    {
        book.pastePatch (0, 1, patch, { 100, 100, 4, 2 });
        CHECK (pixel (book, 1, 101, 100) == Flipbook::getDefaultColour (1));
        CHECK (pixel (book, 1, 102, 100) == Flipbook::getDefaultColour (3));
        CHECK (pixel (book, 1, 103, 101) == Flipbook::getDefaultColour (2));
    }
}

TEST_CASE ("The pen and the eraser keep a size each", "[flipbook]")
{
    // The defaults are the thin and medium of the three sizes there were.
    carve::app::FlipbookToolSizes sizes;
    Flipbook::Brush brush;
    CHECK (brush.size == 2);
    sizes.switchTool (brush, Flipbook::Tool::pen);
    CHECK (brush.size == 2);

    // The eraser starts thicker than the pen.
    sizes.switchTool (brush, Flipbook::Tool::eraser);
    CHECK (brush.tool == Flipbook::Tool::eraser);
    CHECK (brush.size == 5);

    brush.size = 20;
    sizes.switchTool (brush, Flipbook::Tool::pen);
    CHECK (brush.size == 2);

    brush.size = 1;
    sizes.switchTool (brush, Flipbook::Tool::eraser);
    CHECK (brush.size == 20);

    // The fill has none of its own: it is the pen's.
    sizes.switchTool (brush, Flipbook::Tool::fill);
    CHECK (brush.size == 1);

    brush.size = 7;
    sizes.switchTool (brush, Flipbook::Tool::pen);
    CHECK (brush.size == 7);

    sizes.switchTool (brush, Flipbook::Tool::eraser);
    CHECK (brush.size == 20);
}

TEST_CASE ("Brush sizes", "[flipbook]")
{
    using carve::app::FlipbookToolSizes;

    // Every size the three were is still one, so a drawing goes on as it was.
    for (auto old : { 2, 5, 10 })
        CHECK (std::find (Flipbook::brushSizes.begin(), Flipbook::brushSizes.end(), old) != Flipbook::brushSizes.end());

    CHECK (std::is_sorted (Flipbook::brushSizes.begin(), Flipbook::brushSizes.end()));
    CHECK (Flipbook::brushSizes.front() == 1);

    SECTION ("stepping")
    {
        CHECK (FlipbookToolSizes::step (2, 1) == 3);
        CHECK (FlipbookToolSizes::step (5, -1) == 3);
        CHECK (FlipbookToolSizes::step (1, -1) == 1);
        CHECK (FlipbookToolSizes::step (20, 1) == 20);
        CHECK (FlipbookToolSizes::step (14, 3) == 20);

        // From between two, from the nearer.
        CHECK (FlipbookToolSizes::step (11, 1) == 14);
        CHECK (FlipbookToolSizes::step (13, 0) == 14);
        CHECK (FlipbookToolSizes::step (40, -1) == 14);
    }

    SECTION ("a size of one is one pixel")
    {
        Flipbook book;
        Flipbook::Brush b;
        b.size = 1;
        book.drawLine (0, 0, { 100, 100 }, { 100, 100 }, b);

        int painted = 0;
        const auto cell = book.getLayer (0).cells[0]->toIndices();

        for (auto p : cell)
            painted += p != Flipbook::clear ? 1 : 0;

        CHECK (painted == 1);
        CHECK (cell[(size_t) (100 * Flipbook::longSide + 100)] == b.colour);
    }
}

// Found by the GIF fuzzer (fuzz/corpus/gif/frame-bigger-than-canvas.gif): a
// frame's descriptor can claim 65535 x 65535 on a canvas of a few pixels,
// and the decoder set out to make all four billion of them.
TEST_CASE ("A GIF frame bigger than any canvas is not decoded", "[gif]")
{
    // An 8 x 6 canvas with a two-colour palette (red, green), then one frame
    // of `w` x `h` at the top left, its LZW stream empty (all colour 0).
    const auto gif = [] (int w, int h)
    {
        juce::MemoryOutputStream out;
        out.write ("GIF89a", 6);
        out.writeShort (8);
        out.writeShort (6);
        const std::uint8_t screen[] = { 0x80, 0, 0, 255, 0, 0, 0, 255, 0 };
        out.write (screen, sizeof (screen));
        out.writeByte (0x2c);
        out.writeShort (0);
        out.writeShort (0);
        out.writeShort ((short) w);
        out.writeShort ((short) h);
        const std::uint8_t image[] = { 0, 2, 0, 0x3b };
        out.write (image, sizeof (image));
        return out.getMemoryBlock();
    };

    const auto huge = gif (0xffff, 0xffff);
    CHECK (carve::visual::decodeGif (huge.getData(), huge.getSize(), 640, 360).frames.empty());

    // Taller than the canvas, but not absurdly: its rows on the canvas are
    // drawn, the ones below it are not decoded at all.
    const auto tall = gif (8, 4000);
    const auto decoded = carve::visual::decodeGif (tall.getData(), tall.getSize(), 640, 360);
    REQUIRE (decoded.frames.size() == 1);
    CHECK (decoded.frames[0].getPixelAt (7, 5) == juce::Colours::red);
}

TEST_CASE ("A flipbook is saved where only its own file may be written", "[flipbook]")
{
    // What the App Sandbox gives with a file chosen in a panel: that file,
    // and nothing beside it. A folder that takes no new files is the same to
    // the save.
    const auto folder = juce::File::createTempFile ("flipbook-folder");
    REQUIRE (folder.createDirectory());
    const auto file = folder.getChildFile ("chosen.gif");
    REQUIRE (Flipbook().save (file));

    Flipbook book;
    book.insertFrame (1);
    book.drawLine (0, 1, { 5, 5 }, { 600, 300 }, pen (14, 10));

    REQUIRE (folder.setReadOnly (true, false));
    const auto saved = book.save (file);
    folder.setReadOnly (false, false);

    CHECK (saved);
    const auto loaded = Flipbook::load (file);
    REQUIRE (loaded);
    CHECK (loaded->getNumFrames() == 2);
    CHECK (pixel (*loaded, 1, 300, 152) == Flipbook::getDefaultColour (14));

    // Nothing left beside it either.
    CHECK (folder.getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 1);
    folder.deleteRecursively();
}

TEST_CASE ("A flipbook keeps the speed chosen for it", "[flipbook]")
{
    Flipbook book;
    CHECK (! book.getFrameRate());

    for (int i = 1; i < 24; ++i)
        book.insertFrame (i);

    // Never chosen: nothing is said of it, and the GIF goes at what the save
    // is given (a dozen).
    auto loaded = Flipbook::fromGif (book.toGif (1.0 / 12.0).getData(), book.toGif (1.0 / 12.0).getSize());
    REQUIRE (loaded);
    CHECK (! loaded->getFrameRate());

    for (const auto fps : Flipbook::frameRates)
    {
        book.setFrameRate (fps);

        // Chosen: kept, and what every other app plays the GIF at, whatever
        // the save is given.
        const auto gif = book.toGif (0.5);
        loaded = Flipbook::fromGif (gif.getData(), gif.getSize());
        REQUIRE (loaded);
        CHECK (loaded->getFrameRate() == fps);

        const auto decoded = carve::visual::decodeGif (gif.getData(), gif.getSize(), 64, 36);
        double total = 0.0;

        for (const auto d : decoded.delaysSeconds)
            total += d;

        CHECK (std::abs (total - 24.0 / fps) < 0.011);
    }
}

TEST_CASE ("A flipbook without a speed, or with nonsense for one, has none", "[flipbook]")
{
    // The first is a file from before the speed was kept.
    for (const auto* fps : { "", " fps=\"0\"", " fps=\"-8\"", " fps=\"100000\"", " fps=\"fast\"" })
    {
        const auto book = Flipbook::fromArchive (
            writeArchive (juce::String ("<FLIPBOOK version=\"1\" width=\"640\" height=\"360\" frames=\"1\"") + fps
                              + "><LAYER/></FLIPBOOK>", {}));
        REQUIRE (book);
        CHECK (! book->getFrameRate());
    }
}

TEST_CASE ("A picture of a flipbook has its timings only where a speed was chosen", "[flipbook]")
{
    // What a clip whose Speed is the GIF's own plays it by. Without any the
    // renderer goes at a dozen a second, as it did before there was a choice.
    Flipbook book;
    book.insertFrame (1);

    const juce::TemporaryFile temp (Flipbook::fileExtension);
    REQUIRE (book.save (temp.getFile()));
    auto media = carve::visual::decodeMedia (temp.getFile(), 1280, 720);
    REQUIRE (media);
    CHECK (media->delaysSeconds.empty());

    book.setFrameRate (24);
    REQUIRE (book.save (temp.getFile()));
    media = carve::visual::decodeMedia (temp.getFile(), 1280, 720);
    REQUIRE (media);
    CHECK (media->delaysSeconds == std::vector<double> { 1.0 / 24.0, 1.0 / 24.0 });
}

TEST_CASE ("An upright flipbook is drawn, saved and read upright", "[flipbook][upright]")
{
    using Shape = Flipbook::Shape;
    const bool large = GENERATE (false, true);
    Flipbook::Palette colours;

    for (int i = 0; large && i < Flipbook::maxColours; ++i)
        colours.push_back (juce::Colour ((juce::uint8) i, (juce::uint8) (255 - i), 40));

    Flipbook book = large ? Flipbook (colours, Shape::portrait) : Flipbook (Shape::portrait);
    CHECK (book.getCanvas() == juce::Rectangle<int> (360, 640));
    book.insertFrame (1);

    // Down the right edge to the foot, where a 640 x 360 canvas has nothing,
    // and a fill held in by the canvas's own edges.
    Flipbook::Brush brush;
    brush.size = 1;
    brush.colour = 2;
    book.drawLine (0, 0, { 359, 0 }, { 359, 639 }, brush);
    book.drawLine (0, 0, { 0, 630 }, { 359, 630 }, brush);
    brush.tool = Flipbook::Tool::fill;
    brush.colour = 5;
    book.fill (0, 0, { 100, 635 }, brush);

    const auto check = [] (const juce::Image& image, const Flipbook& from)
    {
        REQUIRE (image.getBounds() == juce::Rectangle<int> (360, 640));
        CHECK (image.getPixelAt (359, 300) == from.getColour (2));
        CHECK (image.getPixelAt (0, 639) == from.getColour (5));
        CHECK (image.getPixelAt (358, 631) == from.getColour (5));
        CHECK (image.getPixelAt (100, 629).isTransparent());
    };
    check (book.render (0), book);

    // The GIF any app shows, and the drawing in it.
    const auto gif = book.toGif (0.1);
    const auto shown = carve::visual::decodeGif (gif.getData(), gif.getSize(), 1280, 1280);
    REQUIRE (shown.frames.size() == 2);
    check (shown.frames[0].convertedToFormat (juce::Image::ARGB), book);

    bool damaged = false;
    const auto again = Flipbook::fromGif (gif.getData(), gif.getSize(), &damaged);
    REQUIRE (again);
    CHECK (! damaged);
    CHECK (again->getShape() == Shape::portrait);
    check (again->render (0), *again);
    CHECK (again->isFrameEmpty (1));
}

TEST_CASE ("A flipbook is one of two shapes, and across unless asked", "[flipbook][upright]")
{
    using Shape = Flipbook::Shape;
    CHECK (Flipbook().getShape() == Shape::landscape);

    const auto read = [] (const juce::String& size)
    {
        return Flipbook::fromArchive (writeArchive ("<FLIPBOOK version=\"1\" " + size + " frames=\"1\"><LAYER/></FLIPBOOK>", {}));
    };
    CHECK (read ("width=\"640\" height=\"360\"")->getShape() == Shape::landscape);
    CHECK (read ("width=\"360\" height=\"640\"")->getShape() == Shape::portrait);
    CHECK (! read ("width=\"360\" height=\"360\""));
    CHECK (! read ("width=\"1280\" height=\"180\""));
    CHECK (! read (""));

    // An upright one is still what the song's video asks for.
    CHECK (carve::visual::getFlipbookShape (carve::model::Song::VideoShape::portrait) == Shape::portrait);
    CHECK (carve::visual::getFlipbookShape (carve::model::Song::VideoShape::landscape) == Shape::landscape);
}

TEST_CASE ("A frame from a flipbook of the other shape is fitted whole", "[flipbook][upright]")
{
    using Shape = Flipbook::Shape;
    Flipbook across;
    Flipbook::Brush fill;
    fill.tool = Flipbook::Tool::fill;
    fill.colour = 4;
    across.fill (0, 0, { 0, 0 }, fill);
    const auto cell = across.copyFrame (0).front();

    CHECK (Flipbook::refitted (nullptr, Shape::landscape, Shape::portrait) == nullptr);
    CHECK (Flipbook::refitted (cell, Shape::landscape, Shape::landscape) == cell);

    Flipbook upright (Shape::portrait);
    upright.pasteFrame (0, { Flipbook::refitted (cell, Shape::landscape, Shape::portrait) });
    const auto image = upright.render (0);

    // 360 across, so 202 or 203 tall, in the middle.
    CHECK (image.getPixelAt (0, 320) == Flipbook::getDefaultColour (4));
    CHECK (image.getPixelAt (359, 320) == Flipbook::getDefaultColour (4));
    CHECK (image.getPixelAt (180, 225) == Flipbook::getDefaultColour (4));
    CHECK (image.getPixelAt (180, 415) == Flipbook::getDefaultColour (4));
    CHECK (image.getPixelAt (180, 210).isTransparent());
    CHECK (image.getPixelAt (180, 430).isTransparent());
}
