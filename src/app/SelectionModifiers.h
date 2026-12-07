#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"

// The modifier keys the two grid editors -- the playlist and the piano roll --
// read the same way, in one place so they cannot drift apart again. Both
// editors hold a selection of items on a grid, and the gestures on that
// selection are meant to be one habit, learned once:
//
//   click item              select it (a click on the selection keeps it)
//   Shift / Cmd + click     add to the selection, or take a selected item out
//   drag item               move the whole selection
//   Cmd + drag item         duplicate the selection and move the copies
//   Alt held                ignore the grid while it is held
//   right-click selection   delete the whole selection
//   Shift held              the select tool, for as long as it is held; from
//                           the draw / paint tool its band may start on an item
//   Cmd + rubber band       add to the selection instead of replacing it
//   right-drag              erase whatever the pointer sweeps over
//
// "Cmd" is JUCE's command modifier: the Command key on the Mac and Ctrl
// everywhere else. That is why nothing here may read Ctrl on its own: off the
// Mac it IS the copy key, and a Ctrl that both copied and ignored the grid
// (as it once did) made every Ctrl-drag on Windows do two things at once.
// The scheme is the mainstream one -- Alt frees the grid as in FL Studio,
// Cmd / Ctrl copies, right button erases -- and on a one-button Mac trackpad
// Ctrl-click is the system's right click, which JUCE reports as a popup-menu
// click, so erasing stays one key away there too.
//
// The functions say which key means what; the editors say what to do about it.
namespace carve::app::selection
{

// Erasing beats whichever tool is active. isPopupMenu() is the right button,
// plus Ctrl-click on the Mac. Alt used to erase as well, but Alt is the key
// every other DAW gives a drag to (copy in Logic / Live / Bitwig, no-snap in
// FL), and here it ignores the grid.
//
// Except on a touch screen, which has neither keys nor a right button: there
// the toolbar's eraser latches Alt (LatchedKeyButtons in ActionBar.h), and
// with no grid key to clash with, Alt stays the eraser.
inline bool isEraseGesture (const juce::ModifierKeys& mods)
{
    return mods.isPopupMenu() || (isTouchUi && mods.isAltDown());
}

// Extends the selection rather than replacing it, on a click on an item.
inline bool isExtendModifier (const juce::ModifierKeys& mods)
{
    return mods.isCommandDown() || mods.isShiftDown();
}

// Turns a move into a copy. Cmd alone: Ctrl used to be an alias for it, but
// it is the only modifier the grids had left over, and a key that ignores the
// grid is worth more than a second spelling of one that copies.
inline bool isDuplicateModifier (const juce::ModifierKeys& mods)
{
    return mods.isCommandDown();
}

// Snap is off for as long as this is held, so one note can be nudged off the
// grid without the toolbar toggle being flipped twice around it. Alt, as in
// FL Studio: Shift is the select tool, Cmd copies, and Ctrl cannot be used --
// off the Mac it is Cmd, and on the Mac Ctrl-click is a right click.
inline bool isSnapOverrideModifier (const juce::ModifierKeys& mods)
{
    return ! isTouchUi && mods.isAltDown();
}

// Holding Shift is the select tool for as long as it is held, whatever the
// toolbar says. Picking a few items out of a part being drawn is a constant
// interruption otherwise: switch tool, rubber-band, switch back. The playlist
// lets that band start on a clip, since a painted section leaves no empty bar
// to start one from (PlaylistComponent::bandStartsOnClips).
inline bool isSelectToolOverride (const juce::ModifierKeys& mods)
{
    return mods.isShiftDown();
}

// A rubber band that starts from the current selection rather than replacing
// it. Cmd only: Shift is what asked for the select tool in the first place, so
// it cannot also mean "add", and a Shift-band from the draw tool has to be
// able to start a fresh selection.
inline bool isRubberBandExtendModifier (const juce::ModifierKeys& mods)
{
    return mods.isCommandDown();
}

} // namespace carve::app::selection
