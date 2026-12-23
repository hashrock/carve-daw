// The piano roll's Transpose (src/app/TransposeMenu.h): what it moves, what it
// leaves, and what it says of notes that would leave the keyboard.

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

#include "app/TransposeMenu.h"

using namespace carve;

namespace
{
struct Roll
{
    Roll()
    {
        for (const auto pitch : { 60, 64, 67 })
            pattern.addNote (pitch - 60.0, 1.0, pitch, 100, nullptr);

        roll.setPattern (pattern);
    }

    std::vector<int> pitches() const
    {
        std::vector<int> found;
        for (const auto& note : pattern.getNotes())
            found.push_back (note.getPitch());
        return found;
    }

    // The submenu as the window's menu gets it.
    juce::PopupMenu::Item submenu()
    {
        juce::PopupMenu whole;
        menu.addTo (whole);
        juce::PopupMenu::MenuItemIterator it (whole);
        REQUIRE (it.next());
        return it.getItem();
    }

    // Its nth item chosen.
    void choose (int n)
    {
        const auto item = submenu();
        juce::PopupMenu::MenuItemIterator it (*item.subMenu);
        for (int i = 0; i <= n; ++i)
            REQUIRE (it.next());
        REQUIRE (it.getItem().action != nullptr);
        it.getItem().action();
    }

    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    model::Generator synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    model::Pattern pattern = synth.addPattern ("A", 16.0, nullptr);
    app::PianoRollComponent roll { undo };
    juce::StringArray said;
    app::TransposeMenu menu { roll, [this] (const juce::String& text) { said.add (text); } };
};
} // namespace

TEST_CASE ("The Transpose menu moves the whole pattern with nothing selected", "[transpose]")
{
    Roll r;
    CHECK (r.submenu().text == "Transpose (all notes: 3)");

    r.choose (0);
    CHECK (r.pitches() == std::vector { 72, 76, 79 });
    r.choose (1);
    r.choose (1);
    CHECK (r.pitches() == std::vector { 48, 52, 55 });
    r.choose (2);
    CHECK (r.pitches() == std::vector { 49, 53, 56 });
    r.choose (3);
    CHECK (r.pitches() == std::vector { 48, 52, 55 });
    CHECK (r.said.isEmpty());

    // Each a step of its own, however quickly they followed.
    r.undo.undo();
    CHECK (r.pitches() == std::vector { 49, 53, 56 });
    r.undo.undo();
    CHECK (r.pitches() == std::vector { 48, 52, 55 });
    r.undo.undo();
    r.undo.undo();
    r.undo.undo();
    CHECK (r.pitches() == std::vector { 60, 64, 67 });
    CHECK (! r.undo.canUndo());
}

TEST_CASE ("With notes selected Transpose moves those, and they stay selected", "[transpose]")
{
    Roll r;
    r.roll.selectAllNotes();
    r.pattern.addNote (8.0, 1.0, 40, 100, nullptr);
    REQUIRE (r.roll.getNumSelectedNotes() == 3);
    CHECK (r.submenu().text == "Transpose (selected notes: 3)");

    r.choose (0);
    CHECK (r.pitches() == std::vector { 72, 76, 79, 40 });
    CHECK (r.roll.getNumSelectedNotes() == 3);
    r.undo.undo();
    CHECK (r.pitches() == std::vector { 60, 64, 67, 40 });
}

TEST_CASE ("Transpose moves none of the notes where one would leave the keyboard", "[transpose]")
{
    Roll r;
    r.pattern.addNote (8.0, 1.0, 120, 100, nullptr);
    r.pattern.addNote (9.0, 1.0, 5, 100, nullptr);
    const auto before = r.pattern.state.createCopy();

    r.menu.transpose (12);
    REQUIRE (r.said.size() == 1);
    CHECK (r.said[0] == "Not transposed: the highest note is C9, so it can go up 7 semitones at most");
    r.menu.transpose (-12);
    REQUIRE (r.said.size() == 2);
    CHECK (r.said[1] == "Not transposed: the lowest note is F-1, so it can go down 5 semitones at most");
    CHECK (r.pattern.state.isEquivalentTo (before));
    CHECK (! r.undo.canUndo());

    // As far as it said, and to the very edge.
    r.menu.transpose (7);
    CHECK (r.pitches() == std::vector { 67, 71, 74, 127, 12 });
    CHECK (r.said.size() == 2);
}

TEST_CASE ("Transposed notes keep all they have but their pitch", "[transpose]")
{
    Roll r;
    r.undo.clearUndoHistory();
    auto note = r.pattern.getNote (1);
    note.setLyric (juce::String::fromUTF8 ("\xe3\x81\x82"), nullptr);
    note.setSingParam (model::Note::SingParam::vibrato, 35, nullptr);
    r.pattern.replaceControllerPoints (model::Pattern::Controller::singPitch, 4.0, 5.0, { { 4.0, 1.5f }, { 4.5, -0.5f } }, nullptr);

    auto wanted = r.pattern.state.createCopy();
    for (auto child : wanted)
        if (child.hasType (model::ids::NOTE))
            child.setProperty (model::ids::pitch, (int) child[model::ids::pitch] - 12, nullptr);

    const auto before = r.pattern.state.createCopy();
    r.choose (1);
    CHECK (r.pattern.state.isEquivalentTo (wanted));
    r.undo.undo();
    CHECK (r.pattern.state.isEquivalentTo (before));
}

TEST_CASE ("Transpose is dim where there is nothing to transpose", "[transpose]")
{
    Roll r;
    CHECK (r.submenu().isEnabled);

    // Rows that are drums and not pitches.
    r.roll.setDrumMap ({ { 60, { "Kick" } } });
    CHECK (! r.submenu().isEnabled);
    CHECK (r.submenu().text == "Transpose");
    r.menu.transpose (12);
    CHECK (r.pitches() == std::vector { 60, 64, 67 });

    r.roll.setDrumMap ({});
    r.pattern.clearNotes (nullptr);
    CHECK (! r.submenu().isEnabled);
}

TEST_CASE ("The number typed for Transpose", "[transpose]")
{
    using app::TransposeMenu;
    CHECK (TransposeMenu::readSemitones ("12") == 12);
    CHECK (TransposeMenu::readSemitones ("+7") == 7);
    CHECK (TransposeMenu::readSemitones (" -48 ") == -48);
    CHECK (TransposeMenu::readSemitones ("48") == 48);
    CHECK (TransposeMenu::readSemitones ("0") == 0);

    for (const auto* bad : { "", "-", "49", "-49", "1-2", "+-3", "999" })
        CHECK (! TransposeMenu::readSemitones (bad));

    const auto box = TransposeMenu::createWindow ({ .numNotes = 3, .isSelection = false, .lowestPitch = 60, .highestPitch = 67 });
    auto* editor = box->getTextEditor ("semitones");

    // The editor tells of a change in a message of its own: waited for.
    const auto enabledAfterTyping = [&] (const char* typed, bool wanted)
    {
        editor->setText (typed);
        for (int i = 0; i < 100 && box->getButton (0)->isEnabled() != wanted; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        return box->getButton (0)->isEnabled();
    };
    CHECK (! enabledAfterTyping ("60", false));
    CHECK (enabledAfterTyping ("-5", true));
}

TEST_CASE ("The number goes to the pattern it was asked for", "[transpose]")
{
    Roll r;
    auto other = r.synth.addPattern ("B", 16.0, nullptr);
    other.addNote (0.0, 1.0, 50, 100, nullptr);

    const auto answer = [&r] (const std::function<void()>& meanwhile)
    {
        r.menu.askForSemitones();
        auto* box = r.menu.getOpenWindow();
        REQUIRE (box != nullptr);
        box->getTextEditor ("semitones")->setText ("-5");
        meanwhile();
        box->exitModalState (1);
        for (int i = 0; i < 100 && r.menu.getOpenWindow() != nullptr; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        REQUIRE (r.menu.getOpenWindow() == nullptr);
    };

    answer ([] {});
    CHECK (r.pitches() == std::vector { 55, 59, 62 });

    answer ([&] { r.roll.setPattern (other); });
    CHECK (r.pitches() == std::vector { 55, 59, 62 });
    CHECK (other.getNote (0).getPitch() == 50);
}
