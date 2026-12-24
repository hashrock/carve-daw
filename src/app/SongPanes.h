#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "IconButton.h"
#include "SampleBrowser.h"
#include "TouchUi.h"

namespace carve::app
{

// How far a pane beside the playlist is out, and its way there: put away or
// brought back, its width runs to the new one over a moment rather than
// jumping. It keeps no clock of its own -- the owner says what time it is,
// in milliseconds -- so that a test can.
class PaneSlide
{
public:
    static constexpr double fullMs = 180.0;

    explicit PaneSlide (bool startsOpen) : open (startsOpen), from (startsOpen ? 1.0f : 0.0f), now (from) {}

    // From wherever it is: turned back half way, it takes half the time.
    void setOpen (bool shouldBeOpen, bool animate, double timeMs);

    // Whether there is more to come.
    bool advance (double timeMs);

    // Where it is going, or is: what a button that toggles it shows.
    bool isOpen() const   { return open; }
    bool isMoving() const { return moving; }

    // Any of it on screen, or about to be.
    bool isPresent() const { return open || moving; }

    // 0 put away, 1 all the way out.
    float getAmount() const { return now; }

private:
    bool open, moving = false;
    float from, now;
    double startedMs = 0.0, lengthMs = 0.0;
};

// Where the browser, the playlist, the details and the transport strip go
// between the transport bar and the help bar. Apart from the main component
// so that a test and the playground can lay out the same.
struct SongPanes
{
    static constexpr int detailsWidth = forTouch (210, 260);

    struct Request
    {
        juce::Rectangle<int> area;
        const PaneSlide& browser;
        const PaneSlide& details;
        int stripWidth = 0;          // the transport strip on one line
        int stripHeight = 0;         // on a line of its own, across the area
        int modeRowHeight = 0;       // Pattern / Song's own line, on a touch screen
        bool touch = isTouchUi;
    };

    // Neither pane is squeezed while it moves: each keeps its width and
    // slides past the window's edge, and the playlist has what is left.
    juce::Rectangle<int> browser, details, playlist, strip;

    // Right under the strip, whatever is up below it. With the strip in the
    // playlist's toolbar that is inside the playlist, which keeps the room
    // clear (PlaylistComponent::setGapUnderToolbar).
    juce::Rectangle<int> modeRow;

    // What an open window covers (WindowTabs): the playlist's place, all but
    // the transport and the mode row.
    juce::Rectangle<int> window;

    // The strip at the head of the playlist's toolbar, rather than above.
    bool stripInToolbar = false;

    // The details over the playlist rather than beside it.
    bool detailsAreDrawer = false;

    static SongPanes layOut (const Request&);
};

} // namespace carve::app
