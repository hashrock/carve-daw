#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "TouchUi.h"

// The modifier keys the two grid editors -- the playlist and the piano roll --
// read the same way, in one place so they cannot drift apart again. Both
// editors hold a selection of items on a grid, and the gestures on that
// selection are meant to be one habit, learned once:
//
//   click item              select it (a click on the selection keeps it)
//   select / copy + click   add to the selection, or take a selected item out
//   drag item               move the whole selection
//   copy + drag item        duplicate the selection and move the copies
//   snap held               ignore the grid while it is held
//   right-click selection   delete the whole selection
//   select held             the select tool, for as long as it is held; from
//                           the draw / paint tool its band may start on an item
//   copy + rubber band      add to the selection instead of replacing it
//   right-drag              erase whatever the pointer sweeps over
//
// "copy", "snap" and "select" are three jobs, and Cmd, Alt and Shift are the
// three keys that do them -- in that order unless the user has dealt them out
// differently (Settings > Editing, kept by Shortcuts.h). Each key has exactly
// one job, so no drag can ever mean two things at once.
//
// "Cmd" is JUCE's command modifier: the Command key on the Mac and Ctrl
// everywhere else. That is why nothing here may read Ctrl on its own: off the
// Mac it IS Cmd, and a Ctrl that both copied and ignored the grid (as it once
// did) made every Ctrl-drag on Windows do two things at once. On a one-button
// Mac trackpad Ctrl-click is the system's right click, which JUCE reports as a
// popup-menu click, so erasing stays one key away there too.
//
// The functions say which key means what; the editors say what to do about it.
namespace carve::app::selection
{

enum class Key { command, alt, shift };
enum class Job { copy, ignoreGrid, selectTool };

// Which key does which job. Always a permutation: the only way to change one
// is give(), which hands the key's old job the key being replaced.
struct KeyAssignment
{
    Key copy = Key::command;
    Key ignoreGrid = Key::alt;
    Key selectTool = Key::shift;

    bool operator== (const KeyAssignment&) const = default;

    Key keyFor (Job job) const
    {
        return job == Job::copy ? copy : job == Job::ignoreGrid ? ignoreGrid : selectTool;
    }

    void give (Job job, Key key)
    {
        const auto previous = keyFor (job);

        for (auto* slot : { &copy, &ignoreGrid, &selectTool })
            if (*slot == key)
                *slot = previous;

        (job == Job::copy ? copy : job == Job::ignoreGrid ? ignoreGrid : selectTool) = key;
    }
};

// The assignment in force. Message thread only; written by Shortcuts.cpp. A
// touch screen has no keys to deal out, and its toolbar latches these very
// modifiers (LatchedKeyButtons in ActionBar.h), so there it never changes.
inline KeyAssignment& assignment()
{
    static KeyAssignment current;
    return current;
}

inline bool isHeld (const juce::ModifierKeys& mods, Key key)
{
    switch (key)
    {
        case Key::command: return mods.isCommandDown();
        case Key::alt:     return mods.isAltDown();
        case Key::shift:   return mods.isShiftDown();
    }

    return false;
}

inline bool isHeld (const juce::ModifierKeys& mods, Job job)  { return isHeld (mods, assignment().keyFor (job)); }

// Erasing beats whichever tool is active. isPopupMenu() is the right button,
// plus Ctrl-click on the Mac.
//
// On a touch screen, which has neither keys nor a right button, the toolbar's
// eraser latches Alt instead, and with no grid key to clash with, Alt is the
// eraser there.
inline bool isEraseGesture (const juce::ModifierKeys& mods)
{
    return mods.isPopupMenu() || (isTouchUi && mods.isAltDown());
}

// Extends the selection rather than replacing it, on a click on an item. Not
// the grid key: a drag with it held has to be able to start on a selected
// item, and a click that extends would take that item out instead.
inline bool isExtendModifier (const juce::ModifierKeys& mods)
{
    return isHeld (mods, Job::copy) || isHeld (mods, Job::selectTool);
}

// Turns a move into a copy.
inline bool isDuplicateModifier (const juce::ModifierKeys& mods)
{
    return isHeld (mods, Job::copy);
}

// Snap is off for as long as this is held, so one note can be nudged off the
// grid without the toolbar toggle being flipped twice around it.
inline bool isSnapOverrideModifier (const juce::ModifierKeys& mods)
{
    return ! isTouchUi && isHeld (mods, Job::ignoreGrid);
}

// The same question for a command typed at the keyboard, Cmd+V above all:
// there Cmd is part of the command, so it cannot also be asking for the grid
// to be ignored, whichever job it has.
inline juce::ModifierKeys withoutCommandKey (const juce::ModifierKeys& mods)
{
    return mods.withoutFlags (juce::ModifierKeys::commandModifier);
}

// Holding this is the select tool for as long as it is held, whatever the
// toolbar says. Picking a few items out of a part being drawn is a constant
// interruption otherwise: switch tool, rubber-band, switch back. The playlist
// lets that band start on a clip, since a painted section leaves no empty bar
// to start one from (PlaylistComponent::bandStartsOnClips).
inline bool isSelectToolOverride (const juce::ModifierKeys& mods)
{
    return isHeld (mods, Job::selectTool);
}

// A rubber band that starts from the current selection rather than replacing
// it. The copy key only: the select key is what asked for the select tool in
// the first place, so it cannot also mean "add", and a band from the draw tool
// has to be able to start a fresh selection.
inline bool isRubberBandExtendModifier (const juce::ModifierKeys& mods)
{
    return isHeld (mods, Job::copy);
}

} // namespace carve::app::selection
