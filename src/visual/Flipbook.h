#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace carve::visual
{

// A hand-drawn animation: frames of up to eight layers, over a sheet of
// paper or over nothing, drawn with a palette of twenty colours -- or with a
// GIF's own, up to 256 of them, when it was made from one (FlipbookImport.h)
// -- in the manner of a flipbook. Kept as an
// animated GIF that any app can show, with the layers inside it for this
// one to go on drawing.
//
// Small on purpose. The canvas is a quarter of the video, 640x360 or upright
// 360x640, and is drawn into it doubled, pixel for pixel; a pixel is an index into the
// palette (0 = nothing), in one byte unless it is the 256th colour; and a
// layer's frame with nothing on it holds no pixels at all. A cell is shared and never changed in place, so copying the
// whole flipbook -- an undo step, a pasted frame -- copies no pixels.
class Flipbook
{
public:
    // Which way up the canvas is, for as long as the flipbook lives. Files
    // have always said their size, and both have as many pixels. A build from
    // before the upright one plays its pictures, and will not open it to edit.
    enum class Shape { landscape, portrait };
    static constexpr int longSide = 640, shortSide = 360, numPixels = longSide * shortSide;

    static juce::Rectangle<int> canvasOf (Shape shape)
    {
        return shape == Shape::portrait ? juce::Rectangle<int> (shortSide, longSide) : juce::Rectangle<int> (longSide, shortSide);
    }

    Shape getShape() const                  { return shape; }
    juce::Rectangle<int> getCanvas() const  { return canvasOf (shape); }
    int getWidth() const                    { return getCanvas().getWidth(); }
    int getHeight() const                   { return getCanvas().getHeight(); }

    static constexpr int maxLayers = 8;
    static constexpr int maxFrames = 999;

    // A pixel, or a colour of the palette: 0 is no paint, and the colours
    // are 1..getNumColours(). Wider than a byte for one flipbook only: one
    // of 256 colours, which with no paint makes 257.
    using Index = std::uint16_t;
    static constexpr Index clear = 0;

    // The palette a new flipbook starts with, by index (1..numDefaultColours),
    // or transparent for 0. A palette is never smaller than this.
    static constexpr int numDefaultColours = 20, maxColours = 256;
    static juce::Colour getDefaultColour (Index index);

    using Palette = std::vector<juce::Colour>;   // colour 1 first
    int getNumColours() const  { return (int) colours.size(); }
    const Palette& getPalette() const  { return colours; }

    // The colour nearest `colour` in a palette, by plain RGB distance: that
    // very one, where it is there.
    static Index nearestColour (const Palette&, juce::Colour);

    // This flipbook's colour at palette index `index`, or transparent for 0.
    // A pixel holds the index, not the colour, so changing a colour changes
    // everything drawn in it, on every frame. Always opaque: a colour given
    // with any transparency is made solid.
    juce::Colour getColour (Index index) const;
    void setColour (Index index, juce::Colour);

    // numPixels indices, a byte each where they all fit one.
    class Pixels
    {
    public:
        explicit Pixels (const std::vector<Index>&);

        // As toDeflated() gave them. Nothing when that is not what it is.
        static std::shared_ptr<const Pixels> fromDeflated (const juce::MemoryBlock&, int numColours);

        Index operator[] (size_t i) const  { return wide.empty() ? narrow[i] : wide[i]; }
        std::vector<Index> toIndices() const;
        bool operator== (const Pixels& other) const  { return narrow == other.narrow && wide == other.wide; }

        // As the file has them: the bytes, or two for each, low first.
        juce::MemoryBlock toBytes() const;

        // The same through zlib, kept once made (or read). A flipbook is
        // saved whole after every stroke, and one made from a video would
        // spend seconds on the pictures the stroke was not on. On any thread.
        const juce::MemoryBlock& toDeflated() const;

    private:
        std::vector<std::uint8_t> narrow;
        std::vector<Index> wide;   // only where some index is past a byte
        mutable std::once_flag deflatedMade;
        mutable juce::MemoryBlock deflated;
    };

    // One layer's pixels on one frame, or null for none.
    using Cell = std::shared_ptr<const Pixels>;

    struct Layer
    {
        bool visible = true;
        std::vector<Cell> cells;   // one per frame
    };

    // What a stroke or a fill lays down.
    enum class Tool { pen, eraser, fill };

    // Where in a stroke's footprint paint goes: everywhere, or in a screen
    // of dots, so a flat colour can be shaded without a second colour -- the
    // way a comic's screen tone is. The dots sit on a 45 degree grid 8.5
    // pixels apart, coarse enough to read as dots when the canvas is shown
    // at a half or a quarter, and grow with the level: round, then a checker
    // at 50%, then white dots shrinking. A tone is painted into the pixels,
    // not kept: a file holds what it looked like when it was drawn.
    enum class Tone { solid, dots10, dots25, dots50, dots75 };
    static constexpr int numTones = 5;

    // Whether a tone paints canvas pixel (x, y). Fixed to the canvas, not to
    // the stroke, so strokes and fills in one tone meet without a seam.
    static bool toneCovers (Tone, int x, int y);

    // The brush's diameters, in canvas pixels: from a single pixel, a step
    // the eye can tell from the last at every size -- one pixel apart at the
    // thin end, about half as big again at the thick -- up to a line an
    // eighteenth of the canvas high. Not kept in the file: what was drawn
    // with it is. 2, 5 and 10 were the thin, medium and thick of the three
    // sizes there were.
    static constexpr std::array<int, 8> brushSizes { 1, 2, 3, 5, 7, 10, 14, 20 };
    static constexpr int thinBrush = 2, mediumBrush = 5;

    struct Brush
    {
        Tool tool = Tool::pen;
        int size = thinBrush;
        Tone tone = Tone::solid;
        Index colour = 1;
    };

    // One layer, one empty frame, the default palette, and no paper.
    Flipbook() : Flipbook (Shape::landscape) {}
    explicit Flipbook (Shape);

    // The same with a palette of its own, filled up to the smallest there is
    // with the default colours it has not got, and cut at the largest.
    explicit Flipbook (const Palette&, Shape = Shape::landscape);

    int getNumFrames() const   { return numFrames; }
    int getNumLayers() const   { return (int) layers.size(); }
    const Layer& getLayer (int index) const  { return layers[(size_t) index]; }

    // The paper under every layer, in a colour of its own (not one of the
    // palette's), or none -- a flipbook without paper is drawn over whatever
    // is behind it in the video. Taking the paper away keeps its colour for
    // when it is put back.
    bool hasPaper() const                     { return paperShown; }
    void setHasPaper (bool shouldHavePaper)   { paperShown = shouldHavePaper; }
    juce::Colour getPaperColour() const       { return paperColour; }
    void setPaperColour (juce::Colour c)      { paperColour = c.withAlpha (1.0f); }

    // How fast it plays, in frames a second, or none where nobody has said: a
    // file from before it was kept, or a flipbook whose speed is only its
    // clip's. A clip in a song that has a Speed of its own plays at that, not
    // at this.
    static constexpr std::array<int, 4> frameRates { 8, 12, 15, 24 };
    static constexpr int defaultFrameRate = 12, maxFrameRate = 60;
    std::optional<int> getFrameRate() const    { return frameRate; }
    void setFrameRate (int framesPerSecond)    { frameRate = juce::jlimit (1, maxFrameRate, framesPerSecond); }

    // Frames. A new frame is empty on every layer; a copied one shares the
    // copied frame's cells.
    void insertFrame (int at);
    void insertFrameCopy (int at, int copyOf);
    void removeFrame (int index);   // the last one is kept, emptied
    void moveFrame (int from, int to);

    // A frame's cells, layer by layer, for the clipboard: put back with
    // pasteFrame, onto the same number of layers or fewer.
    std::vector<Cell> copyFrame (int frame) const;
    void pasteFrame (int frame, const std::vector<Cell>& cells);

    // For pixels from a flipbook with another palette: which of this one's
    // colours is nearest each of that one's, by index (0 stays 0), and the
    // pixels said again in them.
    std::vector<Index> matchPalette (const Palette& from) const;
    static Cell recoloured (const Cell&, const std::vector<Index>& indices);

    // For a frame from a flipbook of another shape: the whole of it in the
    // middle of the canvas, made smaller to fit, as the video shows one shape
    // in the other. Through a cell's own shape it is the cell itself.
    static Cell refitted (const Cell&, Shape from, Shape to);

    // Layers, bottom first.
    bool canAddLayer() const  { return getNumLayers() < maxLayers; }
    void insertLayer (int at);
    void duplicateLayer (int index);
    void removeLayer (int index);   // the last one is kept, emptied
    void moveLayer (int from, int to);
    void setLayerVisible (int index, bool visible);

    // Drawing on one layer of one frame, in canvas pixels. A line is the
    // brush stamped along it; a fill paints the area around `at` that has
    // the colour `at` has, on that layer alone.
    void drawLine (int layer, int frame, juce::Point<int> from, juce::Point<int> to, const Brush&);
    void fill (int layer, int frame, juce::Point<int> at, const Brush&);

    // Part of the canvas, picked out to be copied, cut or moved: which
    // pixels, over the smallest rectangle that holds them all.
    struct Selection
    {
        juce::Rectangle<int> area;   // within the canvas; empty for none
        std::vector<bool> inside;    // area's pixels, row by row

        bool isEmpty() const  { return area.isEmpty(); }
        bool contains (int x, int y) const;

        // Every pixel of a rectangle, as much of it as is on the canvas.
        static Selection rectangle (juce::Rectangle<int>, Shape canvas);

        // The pixels a loop drawn through `points` (canvas pixels, closed
        // back to the first) goes round, and the pixels it passes over --
        // the line drawn is part of what it takes. Fewer than three points
        // take nothing.
        static Selection lasso (const std::vector<juce::Point<int>>& points, Shape canvas);

        // Its edge, in canvas pixels: the lines between a pixel inside and
        // one outside, for the marching ants.
        juce::Path getOutline() const;
    };

    // Pixels taken off a layer: clear wherever nothing was, or the
    // selection did not reach. `area` is where they came from.
    struct Patch
    {
        juce::Rectangle<int> area;
        std::vector<Index> pixels;   // area's, row by row

        bool isEmpty() const  { return area.isEmpty(); }
    };

    // What a selection holds on one layer of one frame.
    Patch copySelection (int layer, int frame, const Selection&) const;

    // The selection's pixels on one layer of one frame made clear.
    void clearSelection (int layer, int frame, const Selection&);

    // A patch put down on one layer of one frame, stretched to fill `to`
    // pixel for pixel -- each pixel of `to` takes the patch's pixel under
    // its centre, so a picture made twice as big is each pixel twice, and
    // nothing in between is made up. Where the patch is clear it leaves
    // what is under it; what falls off the canvas is lost.
    void pastePatch (int layer, int frame, const Patch&, juce::Rectangle<int> to);

    // The frame as it is seen: paper, then each visible layer, bottom up.
    // Canvas-sized; transparent where there is neither paper nor paint.
    juce::Image render (int frame) const;

    // Everything in a frame, so the strip can tell an empty one.
    bool isFrameEmpty (int frame) const;

    // The file is an animated GIF of what is seen -- the palette, the
    // paper and clear, each frame held as its own frame rate says, or for
    // `frameSeconds` where it has none -- carrying the drawing itself in
    // an application extension block ahead of the first frame: a zip of a
    // short description and each cell that has anything in it. Any GIF
    // viewer shows the animation and skips the block; this reads the block
    // and ignores the pictures. A GIF without one (any other GIF, or a
    // flipbook saved again by another app) is not a flipbook.
    //
    // load gives nothing when the file is not a flipbook, or one from a newer
    // version. `damaged`, when given, is set when it is a flipbook but some
    // of its cells could not be read: what loaded is not the whole drawing,
    // and must not be saved back over it.
    //
    // A palette of twenty is written as version 1, which every build reads.
    // A larger one is version 2, in a block of another name: a build from
    // before it, which would take the colours it has not got for no paint and
    // save that, sees a GIF that is no flipbook -- it plays the pictures, and
    // does not offer to edit it. Its cells are compressed on their own
    // (Pixels::toDeflated) and only stored in the zip.
    static constexpr int formatVersion = 2;
    static std::optional<Flipbook> load (const juce::File&, bool* damaged = nullptr);
    static std::optional<Flipbook> fromGif (const void* data, size_t size, bool* damaged = nullptr);
    bool save (const juce::File&, double frameSeconds = 1.0 / defaultFrameRate) const;
    juce::MemoryBlock toGif (double frameSeconds) const;

    // Whether a file is a flipbook, from the first few bytes alone.
    static bool isFlipbookFile (const juce::File&);
    static bool isFlipbookData (const void* data, size_t size);

    // The drawing without the pictures: what the GIF carries.
    juce::MemoryBlock toArchive() const;
    static std::optional<Flipbook> fromArchive (const juce::MemoryBlock&, bool* damaged = nullptr);

    static constexpr const char* fileExtension = ".gif";

private:
    Shape shape = Shape::landscape;
    std::vector<Layer> layers;
    int numFrames = 1;
    Palette colours;
    bool paperShown = false;
    juce::Colour paperColour { juce::Colours::white };
    std::optional<int> frameRate;

    Cell& cellAt (int layer, int frame)  { return layers[(size_t) layer].cells[(size_t) frame]; }

    // A copy of a cell to paint into (a fresh empty one for none), and the
    // painted copy put back -- as none, if painting left nothing.
    std::vector<Index> editable (int layer, int frame) const;

    // What render() shows, as indices: the palette's, and paperIndex() where
    // the paper shows.
    Index paperIndex() const  { return (Index) (getNumColours() + 1); }
    std::vector<Index> flatten (int frame) const;
    void store (int layer, int frame, const std::vector<Index>& pixels);
    bool needsLargePalette() const  { return getNumColours() > numDefaultColours; }
};

} // namespace carve::visual
