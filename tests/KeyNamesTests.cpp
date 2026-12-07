// Shortcut text per platform (src/app/KeyNames.h) and the keyboard nudge's
// undo grouping (src/app/NudgeTransactions.h). Both are JUCE core / data
// structures only, so they are tested here without the GUI.

#include <catch2/catch_test_macros.hpp>

#include "app/KeyNames.h"
#include "app/NudgeTransactions.h"

using carve::app::keynames::forPlatform;

namespace
{
    juce::String utf8 (const char* text)   { return juce::String::fromUTF8 (text); }
    juce::String mac (const char* text)    { return forPlatform (utf8 (text), true); }
    juce::String other (const char* text)  { return forPlatform (utf8 (text), false); }

    const char* const cmdSymbol = "\xe2\x8c\x98";
    const char* const shiftSymbol = "\xe2\x87\xa7";
}

TEST_CASE ("Cmd is Ctrl off the Mac and the command symbol on it", "[keynames]")
{
    CHECK (other ("Cmd+D") == "Ctrl+D");
    CHECK (mac ("Cmd+D") == utf8 (cmdSymbol) + "D");
    CHECK (other ("Sample browser (cmd-B)") == "Sample browser (Ctrl+B)");
    CHECK (mac ("Sample browser (cmd-B)") == "Sample browser (" + utf8 (cmdSymbol) + "B)");
}

TEST_CASE ("Chains keep the platform's modifier order", "[keynames]")
{
    CHECK (other ("Redo (shift-cmd-Z)") == "Redo (Ctrl+Shift+Z)");
    CHECK (other ("Shift+Cmd+R") == "Ctrl+Shift+R");
    CHECK (mac ("Shift+Cmd+R") == utf8 (shiftSymbol) + utf8 (cmdSymbol) + "R");
    CHECK (mac ("Cmd+Shift+R") == utf8 (shiftSymbol) + utf8 (cmdSymbol) + "R");
}

TEST_CASE ("A word key keeps a separator", "[keynames]")
{
    CHECK (other ("Zoom in (= key, or cmd-scroll)") == "Zoom in (= key, or Ctrl+scroll)");
    CHECK (mac ("Cmd+drag clip edge") == utf8 (cmdSymbol) + "+drag clip edge");
    CHECK (other ("Cmd+C / Cmd+X") == "Ctrl+C / Ctrl+X");
    CHECK (other ("Cmd+,") == "Ctrl+,");
    CHECK (other ("Clip \xe3\x82\x92 Cmd+\xe3\x83\x89\xe3\x83\xa9\xe3\x83\x83\xe3\x82\xb0")
           == utf8 ("Clip \xe3\x82\x92 Ctrl+\xe3\x83\x89\xe3\x83\xa9\xe3\x83\x83\xe3\x82\xb0"));
}

TEST_CASE ("Lone modifier words and ordinary text are left alone", "[keynames]")
{
    CHECK (other ("Cmd") == "Ctrl");
    CHECK (mac ("Cmd") == utf8 (cmdSymbol));
    CHECK (other ("hold Alt to ignore it") == "hold Alt to ignore it");
    CHECK (mac ("Shift") == "Shift");
    CHECK (other ("Alt+drag") == "Alt+drag");
    CHECK (other ("commander shifts the cmdline") == "commander shifts the cmdline");
    CHECK (other ("right-drag") == "right-drag");
    CHECK (other ("") == "");
}

TEST_CASE ("Nudges in quick succession are one step of undo", "[nudge]")
{
    juce::UndoManager undoManager;
    juce::ValueTree tree ("T");
    carve::app::NudgeTransactions nudges ("Nudge");

    auto nudge = [&] (juce::uint32 now, int value)
    {
        nudges.begin (undoManager, now);
        tree.setProperty ("x", value, &undoManager);
    };

    undoManager.beginNewTransaction();
    tree.setProperty ("x", 0, &undoManager);

    SECTION ("a held key is one transaction")
    {
        nudge (1000, 1);
        nudge (1100, 2);
        nudge (1200, 3);
        undoManager.undo();
        CHECK ((int) tree["x"] == 0);
    }

    SECTION ("a pause starts a new one")
    {
        nudge (1000, 1);
        nudge (1000 + carve::app::NudgeTransactions::windowMs + 1, 2);
        undoManager.undo();
        CHECK ((int) tree["x"] == 1);
    }

    SECTION ("another edit in between starts a new one")
    {
        nudge (1000, 1);
        undoManager.beginNewTransaction();
        tree.setProperty ("y", 1, &undoManager);
        nudge (1100, 2);
        undoManager.undo();
        CHECK ((int) tree["x"] == 1);
        CHECK ((int) tree["y"] == 1);
    }

    SECTION ("an undo in between starts a new one")
    {
        nudge (1000, 1);
        undoManager.undo();
        nudge (1100, 5);
        undoManager.undo();
        CHECK ((int) tree["x"] == 0);
        undoManager.undo();
        CHECK (tree["x"].isVoid());
    }
}
