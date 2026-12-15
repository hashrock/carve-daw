#pragma once

#include <algorithm>
#include <optional>

namespace carve::app
{

// Where a timeline scrolls to keep the playhead on screen while the song
// plays: the playlist's and the piano roll's, one of these each.
//
// It turns pages rather than sliding along: the view stands still until the
// playhead runs off it, then jumps so the playhead is near the left edge. A
// view that slid would repaint whole on every tick, which is what made
// editing during playback lag on the iPad.
//
// Scrolling away by hand wins: the view is left where the user put it, and is
// followed again once the playhead is back on screen (played into view, or
// scrolled to), or the next time playback starts.
//
// Plain numbers, no component, so it is tested without one. All in the
// content's pixels.
class PlayheadFollower
{
public:
    struct View
    {
        int x = 0;              // the viewport's position in the content
        int width = 0;          // how much of the content it shows
        int contentWidth = 0;
        int pinnedLeft = 0;     // covered at its left by what does not scroll (the playlist's row labels)
    };

    // Once a tick. The x the view should move to, or nothing to leave it.
    //
    // `active`: playing, with following switched on. `playheadX`: nothing
    // while the playhead is nowhere in this timeline. `held`: a mouse button
    // or finger is down, so the content must not move under it.
    std::optional<int> update (bool active, std::optional<int> playheadX, const View& view, bool held)
    {
        if (! active)
        {
            wasActive = false;
            return std::nullopt;
        }

        const bool starting = ! wasActive;
        const bool movedByHand = ! starting && view.x != lastX;
        wasActive = true;
        lastX = view.x;

        const auto room = view.width - view.pinnedLeft;
        const auto left = view.x + view.pinnedLeft;
        const bool visible = playheadX && *playheadX >= left && *playheadX < left + room;

        if (starting || visible)
            following = true;
        else if (movedByHand)
            following = false;

        if (! following || visible || ! playheadX || held || room <= 0)
            return std::nullopt;

        const auto furthest = std::max (0, view.contentWidth - view.width);
        const auto target = std::clamp (*playheadX - view.pinnedLeft - room / leadFraction, 0, furthest);

        if (target == view.x)
            return std::nullopt;

        lastX = target;
        return target;
    }

    // How much of the view is left before the playhead after a jump: one part
    // in this many, so what just played is still there to see.
    static constexpr int leadFraction = 10;

private:
    bool wasActive = false;
    bool following = false;
    int lastX = 0;
};

} // namespace carve::app
