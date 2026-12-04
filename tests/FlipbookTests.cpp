// A flipbook: the frames and layers a pad's hand-drawn animation is made of,
// and the file it is kept in. Drawn in the editor, played by the renderer;
// both read only what is here.

#include <catch2/catch_test_macros.hpp>

#include "visual/Flipbook.h"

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

TEST_CASE ("A new flipbook is one empty frame on white paper", "[flipbook]")
{
    Flipbook book;
    CHECK (book.getNumFrames() == 1);
    CHECK (book.getNumLayers() == 1);
    CHECK (book.isFrameEmpty (0));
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
    CHECK (pixel (book, 1, 150, 100) == Flipbook::getColour (5));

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
        CHECK (pixel (book, 0, x, x * 2 / 3) == Flipbook::getColour (1));
}

TEST_CASE ("Layers stack bottom up, and a hidden one is not drawn", "[flipbook]")
{
    Flipbook book;
    book.insertLayer (1);
    book.drawLine (0, 0, { 50, 50 }, { 50, 50 }, pen (5));
    book.drawLine (1, 0, { 50, 50 }, { 50, 50 }, pen (12));

    CHECK (pixel (book, 0, 50, 50) == Flipbook::getColour (12));

    book.setLayerVisible (1, false);
    CHECK (pixel (book, 0, 50, 50) == Flipbook::getColour (5));

    book.setLayerVisible (1, true);
    book.moveLayer (1, 0);
    CHECK (pixel (book, 0, 50, 50) == Flipbook::getColour (5));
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

    // A closed box on layer 0.
    book.drawLine (0, 0, { 100, 100 }, { 200, 100 }, pen (1, 2));
    book.drawLine (0, 0, { 200, 100 }, { 200, 200 }, pen (1, 2));
    book.drawLine (0, 0, { 200, 200 }, { 100, 200 }, pen (1, 2));
    book.drawLine (0, 0, { 100, 200 }, { 100, 100 }, pen (1, 2));

    auto bucket = pen (7);
    bucket.tool = Flipbook::Tool::fill;
    book.fill (0, 0, { 150, 150 }, bucket);

    CHECK (pixel (book, 0, 150, 150) == Flipbook::getColour (7));
    CHECK (pixel (book, 0, 300, 300) == juce::Colours::white);

    SECTION ("a toned fill covers the whole area in its pattern")
    {
        Flipbook other;
        auto dither = bucket;
        dither.tone = Flipbook::Tone::dither50;
        other.fill (0, 0, { 10, 10 }, dither);
        CHECK (pixel (other, 0, 10, 10) == Flipbook::getColour (7));
        CHECK (pixel (other, 0, 11, 10) == juce::Colours::white);
        CHECK (pixel (other, 0, 600, 300) == Flipbook::getColour (7));
    }
}

TEST_CASE ("Copies share their pixels until one is drawn on", "[flipbook]")
{
    Flipbook book;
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
    book.setPaper (Flipbook::clear);
    book.drawLine (1, 2, { 5, 5 }, { 600, 300 }, pen (14, 10));

    const juce::TemporaryFile temp (Flipbook::fileExtension);
    REQUIRE (book.save (temp.getFile()));

    const auto loaded = Flipbook::load (temp.getFile());
    REQUIRE (loaded);
    CHECK (loaded->getNumFrames() == 3);
    CHECK (loaded->getNumLayers() == 2);
    CHECK (! loaded->getLayer (0).visible);
    CHECK (loaded->getPaper() == Flipbook::clear);
    CHECK (loaded->isFrameEmpty (0));
    CHECK (loaded->isFrameEmpty (1));
    CHECK (pixel (*loaded, 2, 300, 152) == pixel (book, 2, 300, 152));
    CHECK (pixel (*loaded, 2, 300, 152) == Flipbook::getColour (14));

    // Empty frames cost nothing on disk.
    CHECK (temp.getFile().getSize() < 20000);
}

TEST_CASE ("A file that is not a flipbook is not read as one", "[flipbook]")
{
    const juce::TemporaryFile temp (Flipbook::fileExtension);
    temp.getFile().replaceWithText ("not a zip");
    CHECK (! Flipbook::load (temp.getFile()));
}

namespace
{
// A flipbook file written by hand: its description, and cells as given.
void writeFlipbook (const juce::File& file, const juce::String& description,
                    const std::vector<std::pair<juce::String, juce::MemoryBlock>>& cells)
{
    juce::ZipFile::Builder zip;
    const auto now = juce::Time::getCurrentTime();
    zip.addEntry (std::make_unique<juce::MemoryInputStream> (description.toRawUTF8(), description.getNumBytesAsUTF8(), true),
                  9, "flipbook.xml", now);

    for (const auto& [path, data] : cells)
        zip.addEntry (std::make_unique<juce::MemoryInputStream> (data, true), 9, path, now);

    file.deleteFile();
    juce::FileOutputStream out (file);
    zip.writeToStream (out, nullptr);
}
} // namespace

TEST_CASE ("A flipbook from a newer version is not read", "[flipbook]")
{
    const juce::TemporaryFile temp (Flipbook::fileExtension);
    writeFlipbook (temp.getFile(),
                   "<FLIPBOOK version=\"2\" width=\"640\" height=\"360\" frames=\"1\"><LAYER/></FLIPBOOK>", {});
    CHECK (! Flipbook::load (temp.getFile()));
}

TEST_CASE ("A cell that cannot be read marks the flipbook damaged", "[flipbook]")
{
    const juce::TemporaryFile temp (Flipbook::fileExtension);
    const juce::String description ("<FLIPBOOK version=\"1\" width=\"640\" height=\"360\" frames=\"2\"><LAYER/></FLIPBOOK>");

    SECTION ("a cell cut short")
    {
        writeFlipbook (temp.getFile(), description, { { "cells/L0F1", juce::MemoryBlock (100, true) } });

        bool damaged = false;
        const auto book = Flipbook::load (temp.getFile(), &damaged);
        REQUIRE (book);
        CHECK (damaged);
    }

    SECTION ("cells not in the file are simply empty")
    {
        writeFlipbook (temp.getFile(), description, {});

        bool damaged = true;
        const auto book = Flipbook::load (temp.getFile(), &damaged);
        REQUIRE (book);
        CHECK (! damaged);
        CHECK (book->getNumFrames() == 2);
    }
}
