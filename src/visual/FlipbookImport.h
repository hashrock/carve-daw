#pragma once

#include <functional>
#include <optional>

#include "Flipbook.h"

// A flipbook made from a GIF that is not one: any animated GIF, or a still.
//
// Its colours stay the GIF's own. All of its frames together are counted, and
// only a GIF of more than a flipbook can hold (256; one with a table for each
// frame can have thousands) is brought down to that many, chosen from what is
// in the pictures. The pictures go onto one layer, in the middle of the
// canvas (which way up: canvasFor) with their shape kept: one that fits is made as many whole times
// bigger as there is room for, so pixel art stays pixel art, and one that does
// not is made smaller, each pixel then the colour of the palette nearest what
// it covers.
//
// A GIF holds each frame for as long as it likes and a flipbook plays all of
// its own at one speed: a frame held longer is repeated for about as long.
namespace carve::visual
{

struct FlipbookImport
{
    Flipbook book;
    int numColours = 0;             // in the GIF, over all its frames
    bool coloursReduced = false;    // there were more than fit
    int framesLeftOut = 0;          // of the GIF's own, past the longest a flipbook can be
};

// Which way up the canvas is for a GIF of this size: as wanted, which is the
// song's video, unless the GIF is itself a whole frame of the other shape, or
// longer -- it is as large in the video either way then, and has more pixels
// to be drawn in on a canvas of its own shape.
Flipbook::Shape canvasFor (int gifWidth, int gifHeight, Flipbook::Shape wanted);

// Nothing when the data is no GIF, or broken before its first frame, or
// `onProgress` (0..1) says false to stop. On any thread.
std::optional<FlipbookImport> importGif (const void* data, size_t size,
                                         const std::function<bool (double)>& onProgress = {},
                                         Flipbook::Shape wanted = Flipbook::Shape::landscape);

} // namespace carve::visual
