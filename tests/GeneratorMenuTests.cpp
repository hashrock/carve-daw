// A row's own menu, chosen from as a finger or a mouse does: by the item's
// words, and what it does by the number the menu gives back. The instruments'
// numbers were once the menu's own too, so "UTAU Singer" opened the Sound
// Library, and "Slate Synth" the box to rename the row.

#include <set>

#include <catch2/catch_test_macros.hpp>

#include "app/AppSettings.h"
#include "app/GeneratorController.h"

using namespace carve;
using G = model::Generator;

namespace
{
struct Item
{
    juce::String path, text;
    int id = 0;
    bool enabled = false, ticked = false;
};

void collect (const juce::PopupMenu& menu, const juce::String& path, std::vector<Item>& into)
{
    for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
    {
        const auto& item = it.getItem();

        if (item.subMenu != nullptr)
            collect (*item.subMenu, path + item.text + "/", into);
        else if (! item.isSeparator && ! item.isSectionHeader)
            into.push_back ({ path, item.text, item.itemID, item.isEnabled, item.isTicked });
    }
}

std::vector<Item> itemsOf (const juce::PopupMenu& menu)
{
    std::vector<Item> items;
    collect (menu, {}, items);
    return items;
}

struct Setup
{
    model::Song song = model::Song::create ("Menu");
    juce::UndoManager undo;
    juce::File folder = juce::File::createTempFile ("carve-menu"), settingsBefore = app::AppSettings::getFolder();
    std::unique_ptr<app::GeneratorController> controller;
    int librariesOpened = 0, setupsOpened = 0;

    Setup()
    {
        // The voicebanks used lately are in the settings: none here.
        folder.createDirectory();
        app::AppSettings::useFolder (folder.getChildFile ("settings"));
        controller = std::make_unique<app::GeneratorController> (song, undo);
        controller->onOpenVoiceLibrary = [this] { ++librariesOpened; };
        controller->onOpenInstrumentForSetup = [this] { ++setupsOpened; };
        controller->onSetOffset = [] (const juce::String&) {};
        controller->onBounceRequested = [] (const juce::String&, bool) {};
        controller->describeBounce = [] (const juce::String&, juce::String&) { return juce::String ("Bars 1-4"); };
    }

    ~Setup()
    {
        controller.reset();
        app::AppSettings::useFolder (settingsBefore);
        folder.deleteRecursively();
    }

    // A row with a clip, so that every line there can be is in its menu.
    G addRow (const char* name, const char* type, const juce::String& lyric)
    {
        auto row = song.addGenerator (name, type, nullptr);
        auto pattern = row.createPattern (nullptr, 4.0);
        pattern.addNote (0.0, 1.0, 60, 100, nullptr).setLyric (lyric, nullptr);
        song.getPlaylist().addClip (row, pattern, 0.0, nullptr);
        controller->setSong (song);
        undo.clearUndoHistory();
        return row;
    }

    void choose (const G& row, const juce::String& text)
    {
        const auto built = controller->buildGeneratorMenu (row.getId());

        for (const auto& item : itemsOf (built.menu))
            if (item.text == text)
            {
                REQUIRE (item.enabled);
                built.chosen (item.id);
                return;
            }

        FAIL ("not in the menu: " << text);
    }

    juce::File makeVoicebank (const juce::String& name)
    {
        const auto bank = folder.getChildFile (name);
        bank.createDirectory();
        bank.getChildFile ("oto.ini").replaceWithText (juce::String::fromUTF8 ("a.wav=さ,0,0,0,0,0\na.wav=ん,0,0,0,0,0\n"));
        return bank;
    }
};

const auto san = juce::String::fromUTF8 ("さん");
}

TEST_CASE ("No two lines of a row's menu give back the same number", "[generator-menu]")
{
    Setup s;

    for (const auto* type : { G::vocalModelType, G::utauType, G::synthType, G::visualSamplerType })
    {
        const auto row = s.addRow ("Row", type, "a");
        std::set<int> seen;

        for (const auto& item : itemsOf (s.controller->buildGeneratorMenu (row.getId()).menu))
        {
            INFO (type << ": " << item.path << item.text << " = " << item.id);
            CHECK (item.id != 0);
            CHECK (seen.insert (item.id).second);
        }
    }
}

TEST_CASE ("Every instrument in a row's menu is what the row becomes", "[generator-menu]")
{
    Setup s;
    std::vector<Item> instruments;
    const auto probe = s.addRow ("Probe", G::vocalModelType, "a");

    for (const auto& item : itemsOf (s.controller->buildGeneratorMenu (probe.getId()).menu))
        if (item.path.startsWith ("Replace Instrument/") && ! item.path.contains ("Plugins"))
            instruments.push_back (item);

    CHECK (instruments.size() >= 16);

    for (const auto& instrument : instruments)
    {
        INFO (instrument.text);
        auto row = s.addRow ("Mine", G::vocalModelType, "a");
        const auto rows = s.song.getNumGenerators();
        s.choose (row, instrument.text);
        CHECK (s.song.getNumGenerators() == rows);
        CHECK (row.getName() == "Mine");

        // The line now ticked is the one chosen.
        for (const auto& item : itemsOf (s.controller->buildGeneratorMenu (row.getId()).menu))
            if (item.path.startsWith ("Replace Instrument/"))
                CHECK (item.ticked == (item.text == instrument.text));
    }

    CHECK (s.librariesOpened == 0);
}

TEST_CASE ("A modelled voice becomes a UTAU singer from the menu, with no voicebank anywhere", "[generator-menu][singer-swap]")
{
    Setup s;
    auto row = s.addRow ("Modelled Voice (JP) 1", G::vocalModelType, san);
    s.choose (row, "UTAU Singer");

    // There and then: the row, its name, a note for each mora.
    CHECK (row.isUtau());
    CHECK (row.getName() == "UTAU Singer 1");
    CHECK (row.getPattern (0).getNotes().size() == 2);
    CHECK (row.getVoicebankFolder() == juce::File());
    CHECK (s.setupsOpened == 1);
    CHECK (s.librariesOpened == 0);

    // One step.
    REQUIRE (s.undo.undo());
    CHECK (row.isVocalModel());
    CHECK (row.getName() == "Modelled Voice (JP) 1");
    CHECK (row.getPattern (0).getNotes().size() == 1);
    CHECK_FALSE (s.undo.canUndo());
    REQUIRE (s.undo.redo());
    REQUIRE (row.isUtau());

    // The Inst tab's "Get a Singer...", and Use in the library: this row's.
    s.controller->getVoiceForSelected();
    CHECK (s.librariesOpened == 1);
    CHECK (s.controller->describeMissingVoice().isNotEmpty());
    const auto bank = s.makeVoicebank ("Bank");
    s.controller->addFromLibrary (app::MediaKind::voicebank, bank);
    CHECK (s.song.getNumGenerators() == 1);
    CHECK (row.getVoicebankFolder() == bank);
    CHECK (row.getPattern (0).getNotes().size() == 2);
}

TEST_CASE ("A modelled voice becomes a UTAU singer from the menu, with the voicebank used last", "[generator-menu][singer-swap]")
{
    Setup s;
    const auto bank = s.makeVoicebank ("Bank");
    s.controller->addFromLibrary (app::MediaKind::voicebank, bank);
    auto row = s.addRow ("Lead", G::vocalModelType, san);
    s.choose (row, "UTAU Singer");

    CHECK (row.isUtau());
    CHECK (row.getName() == "Lead");
    CHECK (row.getVoicebankFolder() == bank);
    CHECK (row.getPattern (0).getNotes().size() == 2);
    CHECK (s.librariesOpened == 0);

    REQUIRE (s.undo.undo());
    CHECK (row.isVocalModel());
    CHECK (row.getSounds().empty());
    CHECK_FALSE (s.undo.canUndo());

    // The menu's own line still opens the library, for a row that sings.
    REQUIRE (s.undo.redo());
    s.choose (row, "Choose Voicebank...");
    CHECK (s.librariesOpened == 1);
    CHECK (row.isUtau());
}

TEST_CASE ("Settings are those of the folder asked for, whichever was asked for first", "[settings]")
{
    const auto before = app::AppSettings::getFolder();
    const auto folder = juce::File::createTempFile ("carve-settings-each");
    const juce::String key = "recentVoicebanks";

    app::AppSettings::useFolder (folder.getChildFile ("one"));
    app::AppSettings::get().setValue (key, "mine");
    app::AppSettings::useFolder (folder.getChildFile ("two"));
    CHECK_FALSE (app::AppSettings::get().containsKey (key));
    app::AppSettings::useFolder (folder.getChildFile ("one"));
    CHECK (app::AppSettings::get().getValue (key) == "mine");

    app::AppSettings::useFolder (before);
    folder.deleteRecursively();
}
