#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "MainComponentActions.h"
#include "SampleSongMenu.h"
#include "Shortcuts.h"

namespace carve::app
{

// The File menu, wherever it is shown: the Mac's menu bar (Main.cpp) and the
// logo menu (TransportBar.cpp), which is the only menu there is on the iPad,
// Windows and Linux. The order is written once, here, and so is what each item
// does; the two used to be lists of their own, and drifted apart.
namespace filemenu
{
    enum class Where
    {
        menuBar,    // with Edit, View and Help beside it, and the shortcuts named
        logoMenu    // with what those menus hold and there is no other place for
    };

    struct Contents
    {
        juce::StringArray recentSongs;   // MainComponentActions::recentSongNames

        // About, the notices, the guide and the updates are in the menu bar
        // where there is one.
       #if JUCE_MAC
        bool needsHelp = false;
       #else
        bool needsHelp = true;
       #endif
        bool checksForUpdates = false;   // updates::available
    };

    // An action's item, in these menus and in the menu bar's others. Never
    // zero, which is a menu closed with nothing chosen. The lists that grow
    // start above every action.
    constexpr int itemId (MainComponentActions::Action action)  { return static_cast<int> (action) + 1; }
    constexpr int firstRecentId = 100, clearRecentId = 150, firstSampleSongId = 200;

    inline juce::PopupMenu build (Where where, const Contents& contents)
    {
        using Action = MainComponentActions::Action;
        const bool inMenuBar = where == Where::menuBar;

        const auto add = [inMenuBar] (juce::PopupMenu& menu, Action action, const juce::String& name, const juce::String& shortcut = {})
        {
            juce::PopupMenu::Item item (name);
            item.itemID = itemId (action);

            if (bool hasNoKey = false; inMenuBar && shortcut.isNotEmpty())
                if (const auto filled = shortcuts::fill (shortcut, &hasNoKey); ! hasNoKey)
                    item.shortcutKeyDescription = filled;

            menu.addItem (std::move (item));
        };

        juce::PopupMenu recent;

        for (int i = 0; i < contents.recentSongs.size(); ++i)
            recent.addItem (firstRecentId + i, contents.recentSongs[i]);

        // At the end, as in every Mac app's Open Recent. No confirmation: what
        // it throws away is a list of shortcuts, not anything that was made.
        recent.addSeparator();
        recent.addItem (clearRecentId, TRANS ("Clear Menu"));

        juce::PopupMenu menu;
        add (menu, Action::newSong, TRANS ("New"));
        add (menu, Action::openSong, TRANS ("Open..."));

        // Greyed rather than hidden with nothing in it: a menu that grows an
        // item is harder to learn than one whose item is dim at first.
        menu.addSubMenu (TRANS ("Open Recent"), recent, ! contents.recentSongs.isEmpty());
        menu.addSubMenu (TRANS ("Open Sample Song"), samplesongmenu::build (itemId (Action::openDemoSong), firstSampleSongId));

        // The menu bar's belongs to whichever window is in front, as Cmd+W
        // does; the logo is in the song's own window.
        add (menu, inMenuBar ? Action::closeFrontWindow : Action::closeSong, TRANS ("Close"), "Cmd+W");

        menu.addSeparator();
        add (menu, Action::save, TRANS ("Save"), "Cmd+S");
        add (menu, Action::saveAs, TRANS ("Save As..."), "Shift+Cmd+S");
        menu.addSeparator();

        juce::PopupMenu importing;
        add (importing, Action::openUst, TRANS ("UST and Backing..."));
        add (importing, Action::importMidi, TRANS ("MIDI as Song..."));
        menu.addSubMenu (TRANS ("Import"), importing);

        juce::PopupMenu exporting;
        add (exporting, Action::exportWav, TRANS ("Export..."), "<exportSong>");
        add (exporting, Action::exportBundle, TRANS ("Export Song with Media..."));
        menu.addSubMenu (TRANS ("Export"), exporting);
        add (menu, Action::quickVideo, TRANS ("Quick Video..."));

        if (inMenuBar)
            return menu;

        menu.addSeparator();

        // The toolbar has buttons for these only where there is room, which a
        // phone has not. In the menu bar they are with the other windows, in
        // View, in the same order.
        add (menu, Action::openMixer, TRANS ("Mixer"));
        add (menu, Action::openVideo, TRANS ("Video Preview..."));

        juce::PopupMenu tools;
        add (tools, Action::analyzer, TRANS ("Analyzer..."));
        add (tools, Action::mixCheck, TRANS ("Mix Check..."));
        menu.addSubMenu (TRANS ("Tools"), tools);

        // Not a level down: it is for a note that will not stop.
        add (menu, Action::resetSound, TRANS ("Reset Sound"));
        add (menu, Action::soundLibrary, TRANS ("Sound Library..."));

        // Here on every system, the application menu notwithstanding: a
        // student looking for the settings looks in the app's own menu first,
        // not at the top of the screen.
        add (menu, Action::settings, TRANS ("Settings..."));

        // Not optional: About is where the licence terms are shown.
        if (contents.needsHelp)
        {
            juce::PopupMenu help;
            add (help, Action::openGuide, TRANS ("Quick Start Guide"));

            if (contents.checksForUpdates)
                add (help, Action::checkForUpdates, TRANS ("Check for Updates..."));

            help.addSeparator();
            add (help, Action::about, TRANS ("About <name>").replace ("<name>", "Carve DAW"));
            add (help, Action::notices, TRANS ("Third-Party Notices..."));

            menu.addSeparator();
            menu.addSubMenu (TRANS ("Help"), help);
        }

        return menu;
    }

    // What an item of either menu, or itemId's of another, was chosen to do.
    inline void choose (int chosen, MainComponentActions& actions)
    {
        if (chosen <= 0)
            return;

        if (chosen == clearRecentId)
            actions.clearRecentSongs();
        else if (chosen >= firstSampleSongId)
            actions.openSampleSong (chosen - firstSampleSongId);
        else if (chosen >= firstRecentId)
            actions.openRecentSong (chosen - firstRecentId);
        else
            actions.perform (static_cast<MainComponentActions::Action> (chosen - 1));
    }
} // namespace filemenu

} // namespace carve::app
