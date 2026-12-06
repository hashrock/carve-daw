#pragma once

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
    int pen = visual::Flipbook::brushSizes[0];

    // A size up from the pen's: an eraser is mostly for clearing.
    int eraser = visual::Flipbook::brushSizes[1];

    int& of (visual::Flipbook::Tool tool)  { return tool == visual::Flipbook::Tool::eraser ? eraser : pen; }

    // `brush` over to `tool`: the size it had is kept for the tool it was,
    // and it takes up the size kept for this one.
    void switchTool (visual::Flipbook::Brush& brush, visual::Flipbook::Tool tool)
    {
        of (brush.tool) = brush.size;
        brush.tool = tool;
        brush.size = of (tool);
    }
};

} // namespace carve::app
