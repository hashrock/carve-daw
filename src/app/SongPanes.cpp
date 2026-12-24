#include "SongPanes.h"

#include <cmath>

namespace carve::app
{

void PaneSlide::setOpen (bool shouldBeOpen, bool animate, double timeMs)
{
    if (moving)
        advance (timeMs);

    const auto target = shouldBeOpen ? 1.0f : 0.0f;

    if (! animate)
    {
        open = shouldBeOpen;
        moving = false;
        now = target;
        return;
    }

    if (open == shouldBeOpen)
        return;   // there, or on its way

    open = shouldBeOpen;
    from = now;
    startedMs = timeMs;
    lengthMs = fullMs * std::abs (target - from);
    moving = lengthMs > 0.0;
}

bool PaneSlide::advance (double timeMs)
{
    if (! moving)
        return false;

    const auto target = open ? 1.0f : 0.0f;
    const auto part = juce::jlimit (0.0, 1.0, (timeMs - startedMs) / lengthMs);

    // Quick off the press and gentle to a stop.
    const auto left = 1.0 - part;
    now = target + (from - target) * (float) (left * left * left);

    if (part >= 1.0)
    {
        now = target;
        moving = false;
    }

    return moving;
}

SongPanes SongPanes::layOut (const Request& request)
{
    // Paint, Select (and Erase, Add) and zoom.
    constexpr int toolsWidth = forTouch (140, 290);

    // Below this beside both panes, a touch screen has the details over the
    // playlist instead.
    constexpr int leastPlaylistWidth = 600;

    SongPanes result;
    auto area = request.area;

    // What goes where is decided as if a pane on its way were all the way
    // out: it changes once, before one comes or after one has gone, and
    // never half way.
    const auto browserColumn = request.browser.isPresent() ? SampleBrowser::preferredWidth : 0;

    // The browser is a column beside the playlist, taking its width: over
    // the playlist it covered the rows its files are dragged onto. The
    // details are a column too where the playlist keeps room enough beside
    // both -- an iPad held sideways. Held upright they would leave a sliver,
    // so there they are a drawer, out only while wanted.
    result.detailsAreDrawer = request.touch && area.getWidth() - browserColumn - detailsWidth < leastPlaylistWidth;
    const auto detailsColumn = request.details.isPresent() && ! result.detailsAreDrawer ? detailsWidth : 0;

    // The transport strip goes at the head of the playlist's toolbar, over
    // the view it plays. Where the playlist is too narrow for both it takes
    // a line of its own across the window, above the browser and the details.
    result.stripInToolbar = area.getWidth() - browserColumn - detailsColumn >= request.stripWidth + toolsWidth;

    if (! result.stripInToolbar)
    {
        result.strip = area.removeFromTop (request.stripHeight);
        result.modeRow = area.removeFromTop (request.modeRowHeight);
    }

    const auto shownOf = [] (const PaneSlide& slide, int width) { return juce::roundToInt (slide.getAmount() * (float) width); };

    const auto browserShown = shownOf (request.browser, SampleBrowser::preferredWidth);
    result.browser = area.withWidth (SampleBrowser::preferredWidth)
                         .translated (browserShown - SampleBrowser::preferredWidth, 0);
    area.removeFromLeft (browserShown);

    const auto detailsShown = shownOf (request.details, detailsWidth);
    result.details = area.withLeft (area.getRight() - detailsShown).withWidth (detailsWidth);

    if (result.detailsAreDrawer)
        // Under the toolbar, so the tools and the transport stay in reach.
        result.details.removeFromTop (toolStrip::height + (result.stripInToolbar ? request.modeRowHeight : 0));
    else
        area.removeFromRight (detailsShown);

    result.playlist = area;

    if (result.stripInToolbar)
    {
        result.strip = area.withSize (request.stripWidth, toolStrip::height);
        area.removeFromTop (toolStrip::height);
        result.modeRow = area.removeFromTop (request.modeRowHeight);
    }

    result.window = area;

    return result;
}

} // namespace carve::app
