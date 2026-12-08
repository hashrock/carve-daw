#pragma once

#include <algorithm>
#include <optional>

// The arithmetic of the Generator window's split view (GeneratorSplit.h): the
// instrument above, the piano roll below, a divider between them. Kept apart
// from the components so it can be checked without a window.

namespace carve::app::splitlayout
{

// How much of `available` (the body's height less the divider) the
// instrument gets. It asks for `wanted` -- its own natural height, or where
// the divider was dragged to -- and gets it while the roll keeps
// `minBottom` and the instrument at least `minTop`. When the window is too
// short for both minimums the instrument gets its minimum (at most half) and
// the roll the rest: the instrument can scroll in a strip, the roll's toolbar
// and lane leave no rows if it is squeezed. Neither side ever disappears.
// Below its wish the instrument scrolls rather than shrinks (GeneratorSplit's
// top pane).
constexpr int topHeight (int available, int wanted, int minTop, int minBottom)
{
    if (available <= 0)
        return 0;

    const auto low = std::min (minTop, available / 2);
    const auto high = std::max (low, available - minBottom);
    return std::clamp (wanted, low, high);
}

// The size the instrument's content is laid out at inside a pane of
// `paneW` x `paneH`: never below what it cannot do without (`minW` x `minH`,
// a plugin's fixed picture or the pad grid), otherwise the pane. When one
// direction overflows, its scroll bar (`bar` thick) takes room from the
// other, which may then overflow in turn.
struct Size { int width = 0, height = 0; };

constexpr Size scrolledContentSize (int paneW, int paneH, int minW, int minH, int bar)
{
    auto w = paneW, h = paneH;
    bool across = minW > w, down = minH > h;

    if (across)
        h -= bar;
    if (! down && minH > h)
        down = true;
    if (down)
        w -= bar;
    // The bar down the side made it overflow across: a bar across too.
    if (! across && minW > w)
        h -= bar;

    return { std::max (w, minW), std::max (h, minH) };
}

} // namespace carve::app::splitlayout
