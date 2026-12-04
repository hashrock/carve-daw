#pragma once

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include <juce_graphics/juce_graphics.h>

namespace carve::visual
{

// A hand-drawn animation: frames of up to eight layers over a sheet of
// paper, drawn with a fixed palette, in the manner of a flipbook. What a
// visual sampler's pad plays when it is not playing a picture file.
//
// Small on purpose. The canvas is a quarter of the video's 1280x720 and is
// drawn into it doubled, pixel for pixel; a pixel is one byte, an index into
// the palette (0 = nothing); and a layer's frame with nothing on it holds no
// pixels at all. A cell is shared and never changed in place, so copying the
// whole flipbook -- an undo step, a pasted frame -- copies no pixels.
class Flipbook
{
public:
    static constexpr int width = 640, height = 360;
    static constexpr int maxLayers = 8;
    static constexpr int maxFrames = 999;
    static constexpr int numColours = 20;

    // Palette index 0: no paint. Colours are 1..numColours.
    static constexpr std::uint8_t clear = 0;

    // The colour of palette index `index` (1..numColours), or transparent
    // for 0.
    static juce::Colour getColour (std::uint8_t index);

    // One layer's pixels on one frame, width * height indices, or null for
    // none.
    using Cell = std::shared_ptr<const std::vector<std::uint8_t>>;

    struct Layer
    {
        bool visible = true;
        std::vector<Cell> cells;   // one per frame
    };

    // What a stroke or a fill lays down.
    enum class Tool { pen, eraser, fill };

    // Where in a stroke's footprint paint goes: everywhere, or in a pattern,
    // so a flat colour can be shaded without a second colour.
    enum class Tone { solid, dither50, dither25, stripes };

    static constexpr std::array<int, 3> brushSizes { 2, 5, 10 };

    struct Brush
    {
        Tool tool = Tool::pen;
        int size = brushSizes[0];
        Tone tone = Tone::solid;
        std::uint8_t colour = 1;
    };

    // One layer, one empty frame, white paper.
    Flipbook();

    int getNumFrames() const   { return numFrames; }
    int getNumLayers() const   { return (int) layers.size(); }
    const Layer& getLayer (int index) const  { return layers[(size_t) index]; }

    // The paper under every layer: a palette colour, or clear for none --
    // a flipbook on clear paper is drawn over whatever is behind it in the
    // video.
    std::uint8_t getPaper() const        { return paper; }
    void setPaper (std::uint8_t index)   { paper = index <= numColours ? index : paper; }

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

    // The frame as it is seen: paper, then each visible layer, bottom up.
    // Canvas-sized; transparent where there is neither paper nor paint.
    juce::Image render (int frame) const;

    // Everything in a frame, so the strip can tell an empty one.
    bool isFrameEmpty (int frame) const;

    // The file: a zip of a short description and each cell that has
    // anything in it, compressed. Nothing when it is not a flipbook, or one
    // from a newer version. `damaged`, when given, is set when the file is a
    // flipbook but some of its cells could not be read: what loaded is not
    // the whole drawing, and must not be saved back over it.
    static constexpr int formatVersion = 1;
    static std::optional<Flipbook> load (const juce::File&, bool* damaged = nullptr);
    bool save (const juce::File&) const;

    static constexpr const char* fileExtension = ".flip";

private:
    std::vector<Layer> layers;
    int numFrames = 1;
    std::uint8_t paper = 0;

    Cell& cellAt (int layer, int frame)  { return layers[(size_t) layer].cells[(size_t) frame]; }

    // A copy of a cell to paint into (a fresh empty one for none), and the
    // painted copy put back -- as none, if painting left nothing.
    std::vector<std::uint8_t> editable (int layer, int frame) const;
    void store (int layer, int frame, std::vector<std::uint8_t>&& pixels);
};

} // namespace carve::visual
