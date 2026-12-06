#pragma once

#include <cstdlib>

#include "visual/Flipbook.h"

namespace carve::app
{

// The size each of the Flipbook editor's tools keeps: the eraser has its
// own, so going over to it and back to the pen finds each as it was left.
// The fill has no size, and shares the pen's -- that is what the brush row
// shows while it is in use. Kept only while the editor is open, like the
// rest of the brush. See tests/FlipbookTests.cpp.
struct FlipbookToolSizes
{
    int pen = visual::Flipbook::thinBrush;

    // Thicker than the pen's: an eraser is mostly for clearing.
    int eraser = visual::Flipbook::mediumBrush;

    int& of (visual::Flipbook::Tool tool)  { return tool == visual::Flipbook::Tool::eraser ? eraser : pen; }

    // `brush` over to `tool`: the size it had is kept for the tool it was,
    // and it takes up the size kept for this one.
    void switchTool (visual::Flipbook::Brush& brush, visual::Flipbook::Tool tool)
    {
        of (brush.tool) = brush.size;
        brush.tool = tool;
        brush.size = of (tool);
    }

    // The size `steps` along Flipbook::brushSizes from `size`, held at
    // either end. A size between two of them steps from the nearer.
    static int step (int size, int steps)
    {
        const auto& sizes = visual::Flipbook::brushSizes;
        int nearest = 0;

        for (int i = 1; i < (int) sizes.size(); ++i)
            if (std::abs (sizes[(size_t) i] - size) < std::abs (sizes[(size_t) nearest] - size))
                nearest = i;

        return sizes[(size_t) juce::jlimit (0, (int) sizes.size() - 1, nearest + steps)];
    }
};

} // namespace carve::app
