#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "SongPanes.h"
#include "TouchUi.h"

namespace carve::app
{

// The two views a phone shows, one at a time: the Playlist, and the Piano Roll
// on the pattern of a clip opened from it, with a button that goes back. Not
// tabs: the roll is always some clip's, and a tab for it says neither whose
// nor what it shows with none picked.
enum class PhoneView { playlist, pianoRoll };

// Where everything goes on a phone held upright: the document along the top,
// Pattern / Song under it, one view, and at the bottom, where a thumb is, the transport. The
// details come up from the bottom as a sheet, and stop above the transport so
// that what is being changed can be played and heard.
//
// Apart from the main component, as SongPanes is, so that a test and the
// playground can lay out the same.
struct PhoneLayout
{
    // By the width the app has now rather than by the device: TouchMetrics.h
    // is decided at compile time, and one iOS build runs on both. No iPad is
    // narrower than 744, and no phone held upright wider than 440.
    static bool appliesTo (int width, bool touch = isTouchUi)  { return touch && width > 0 && width < 600; }

    static constexpr int transportHeight = 60;

    // From the screen's sides to the first and last thing in every bar.
    static constexpr int margin = 8;
    static constexpr int gap = 8;   // between two of them that are not joined

    struct Request
    {
        juce::Rectangle<int> area;
        int topBarHeight = 0;
        int tabsHeight = 0;   // the open windows' (WindowTabs), while there are any
        int modeRowHeight = 0;
        bool windowUp = false;   // one of them is, rather than the song
        const PaneSlide& details;
    };

    // The mode row is under the top bar, or right under the tabs while a
    // window is up: the top bar is the song's, and goes under the window.
    juce::Rectangle<int> tabs, topBar, modeRow, view, transport;

    // What an open window covers: all but its tabs, the mode row and the
    // transport, so the song can be heard while it is mixed.
    juce::Rectangle<int> window;

    // At its full height even on its way, slid down behind the transport.
    juce::Rectangle<int> sheet;

    static PhoneLayout layOut (const Request&);
};

} // namespace carve::app
