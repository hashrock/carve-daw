// The File menu (app/FileMenu.h), in the Mac's menu bar and under the logo:
// one order for both, every item doing what it says, and Cmd+W closing the
// window it was pressed in.

#include <catch2/catch_test_macros.hpp>

#include "app/CloseShortcut.h"
#include "app/FileMenu.h"

using namespace carve::app;
using Action = MainComponentActions::Action;

namespace
{
// Its lines as text: "-" for a separator, a submenu's own indented under it.
juce::StringArray linesOf (const juce::PopupMenu& menu, const juce::String& indent = {})
{
    juce::StringArray lines;

    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        const auto& item = it.getItem();
        lines.add (indent + (item.isSeparator ? "-" : item.text));

        // The sample songs are the model's to list.
        if (item.subMenu != nullptr && item.text != "Open Sample Song")
            lines.addArray (linesOf (*item.subMenu, indent + "  "));
    }

    return lines;
}

void collectIds (const juce::PopupMenu& menu, juce::Array<int>& ids)
{
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        if (it.getItem().subMenu != nullptr)
            collectIds (*it.getItem().subMenu, ids);
        else if (! it.getItem().isSeparator)
            ids.add (it.getItem().itemID);
    }
}

struct Chosen final : MainComponentActions
{
    void confirmDiscardChanges (std::function<void (bool)>) override {}
    void perform (Action action) override              { performed = action; }
    bool isBrowserShown() const override               { return false; }
    bool areDetailsShown() const override              { return false; }
    bool isTypingKeyboardOn() const override           { return false; }
    juce::StringArray recentSongNames() override       { return {}; }
    void openRecentSong (int index) override           { recent = index; }
    void clearRecentSongs() override                   { cleared = true; }
    void openSampleSong (int index) override           { sample = index; }
    void startCoreSongBench (const juce::File&, double, int) override {}
    void openSongFromSystem (const juce::File&) override {}
    bool goBack() override { return false; }
    void stopPlaying() override {}
    void openSoundLibrary (const juce::String&) override {}

    std::optional<Action> performed;
    std::optional<int> recent, sample;
    bool cleared = false;
};

struct Window final : juce::DocumentWindow
{
    Window() : DocumentWindow ("Window", juce::Colours::black, allButtons, false) {}
    void closeButtonPressed() override  { ++closed; }
    int closed = 0;
};

const juce::KeyPress cmdW ('w', juce::ModifierKeys::commandModifier, 0);
} // namespace

TEST_CASE ("The File menu is in one order in both its places", "[filemenu]")
{
    const juce::StringArray shared { "New", "Open...", "Open Recent", "  A.carve", "  -", "  Clear Menu", "Open Sample Song", "Close", "-",
                                     "Save", "Save As...", "-",
                                     "Import", "  UST and Backing...", "  MIDI as Song...",
                                     "Export", "  Export...", "  Export Song with Media...", "Quick Video..." };
    const juce::StringArray onlyLogo { "-", "Mixer", "Video Preview...", "Tools", "  Analyzer...", "  Mix Check...", "Reset Sound", "Sound Library...", "Settings..." };
    const juce::StringArray help { "-", "Help", "  Quick Start Guide", "  Check for Updates...", "  -", "  About Carve DAW", "  Third-Party Notices..." };

    const auto lines = [] (filemenu::Where where, bool needsHelp)
    {
        return linesOf (filemenu::build (where, { .recentSongs = { "A.carve" }, .needsHelp = needsHelp, .checksForUpdates = true })).joinIntoString ("\n");
    };

    auto expected = shared;
    CHECK (lines (filemenu::Where::menuBar, false) == expected.joinIntoString ("\n"));
    expected.addArray (onlyLogo);
    CHECK (lines (filemenu::Where::logoMenu, false) == expected.joinIntoString ("\n"));
    expected.addArray (help);
    CHECK (lines (filemenu::Where::logoMenu, true) == expected.joinIntoString ("\n"));
}

TEST_CASE ("Every item of the File menu has an id of its own and does one thing", "[filemenu]")
{
    for (const auto where : { filemenu::Where::menuBar, filemenu::Where::logoMenu })
    {
        juce::Array<int> ids;
        collectIds (filemenu::build (where, { .recentSongs = { "A.carve", "B.carve" }, .needsHelp = true, .checksForUpdates = true }), ids);

        juce::SortedSet<int> seen;

        for (const auto id : ids)
        {
            CHECK (id > 0);
            CHECK (seen.add (id));

            Chosen chosen;
            filemenu::choose (id, chosen);
            CHECK ((chosen.performed ? 1 : 0) + (chosen.recent ? 1 : 0) + (chosen.sample ? 1 : 0) + (chosen.cleared ? 1 : 0) == 1);
        }

        // The menu bar's Close is the front window's; the logo's the song's.
        const bool inBar = where == filemenu::Where::menuBar;
        CHECK (seen.contains (filemenu::itemId (Action::closeFrontWindow)) == inBar);
        CHECK (seen.contains (filemenu::itemId (Action::closeSong)) == ! inBar);
    }

    Chosen chosen;
    filemenu::choose (0, chosen);   // closed with nothing chosen
    CHECK (! chosen.performed);
    filemenu::choose (filemenu::firstRecentId + 1, chosen);
    CHECK (chosen.recent == 1);
    filemenu::choose (filemenu::firstSampleSongId + 2, chosen);
    CHECK (chosen.sample == 2);
}

TEST_CASE ("Cmd+W closes the window it was pressed in, and the song in the main one", "[filemenu]")
{
    juce::ScopedJuceInitialiser_GUI gui;
    juce::Component content;
    Window main, other;
    main.setContentNonOwned (&content, false);

    int songsClosed = 0;
    CloseShortcut shortcut (content, [&songsClosed] { ++songsClosed; });

    CHECK (shortcut.keyPressed (cmdW, &other));
    CHECK (other.closed == 1);
    CHECK (songsClosed == 0);

    // The main window's own close button would quit.
    CHECK (shortcut.keyPressed (cmdW, &main));
    CHECK (main.closed == 0);
    CHECK (songsClosed == 1);

    // Another key, and a question on screen, are left alone.
    CHECK (! shortcut.keyPressed (juce::KeyPress ('w'), &other));
    juce::AlertWindow question ("Unsaved changes", {}, juce::MessageBoxIconType::NoIcon);
    shortcut.close (&question);
    CHECK (other.closed == 1);
    CHECK (songsClosed == 1);

    shortcut.close (nullptr);
    CHECK (songsClosed == 2);
}
