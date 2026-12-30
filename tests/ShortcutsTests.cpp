// The keys the user can change (src/app/Shortcuts.h) and what they reach: the
// settings file, the texts that name them, and the piano roll's own keyboard
// and double click.

#include <catch2/catch_test_macros.hpp>

#include "app/PianoRollComponent.h"
#include "app/Shortcuts.h"
#include "app/TouchSettings.h"

using namespace carve;
using namespace carve::app;
using shortcuts::Command;
using juce::KeyPress;

namespace
{
constexpr int cmd = juce::ModifierKeys::commandModifier;
constexpr int alt = juce::ModifierKeys::altModifier;
constexpr int shift = juce::ModifierKeys::shiftModifier;

// The keys are the app's, one set for the process, so every test puts them
// back and lets go of its file.
struct Defaults
{
    Defaults()   { reset(); }
    ~Defaults()  { reset(); }

    static void reset()
    {
        shortcuts::attachTo (nullptr);
        shortcuts::restoreDefaults();
    }
};

struct SettingsFile
{
    juce::TemporaryFile temporary { ".settings" };
    juce::PropertiesFile file { temporary.getFile(), juce::PropertiesFile::Options() };
};

juce::MouseEvent doubleClickAt (juce::Component& c, juce::Point<float> position, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), position, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
             &c, &c, now, position, now, 2, false };
}
} // namespace

TEST_CASE ("The definitions are in the enum's order and no two clash", "[shortcuts]")
{
    const Defaults defaults;
    const auto& all = shortcuts::definitions();

    for (size_t i = 0; i < all.size(); ++i)
    {
        INFO (all[i].id);
        CHECK ((size_t) all[i].command == i);
        CHECK_FALSE (shortcuts::isReserved (all[i].defaultKey));

        // Giving a command the key it has takes it from nobody.
        CHECK (shortcuts::assign (all[i].command, all[i].defaultKey).lostTheirKey.empty());
    }
}

TEST_CASE ("A key is taken from a command heard in the same place, and shared otherwise", "[shortcuts]")
{
    const Defaults defaults;

    // The roll's Q becomes the select tool's, which both grids hear.
    auto result = shortcuts::assign (Command::selectTool, KeyPress ('q'));
    REQUIRE (result.accepted);
    CHECK (result.lostTheirKey == std::vector<Command> { Command::quantise });
    CHECK_FALSE (shortcuts::keyFor (Command::quantise).isValid());
    CHECK_FALSE (shortcuts::matches (KeyPress ('q'), Command::quantise));
    CHECK (shortcuts::matches (KeyPress ('Q', juce::ModifierKeys(), 'q'), Command::selectTool));

    // The app's Cmd+B stays the app's: the grids hear it first.
    result = shortcuts::assign (Command::duplicate, KeyPress ('b', cmd, 0));
    CHECK (result.lostTheirKey.empty());
    CHECK (result.alsoUsing == std::vector<Command> { Command::browser });
    CHECK (shortcuts::matches (KeyPress ('b', cmd, 0), Command::browser));

    // The playlist and the roll never have the keyboard together.
    result = shortcuts::assign (Command::paintTool, KeyPress ('d'));
    CHECK (result.lostTheirKey.empty());
    CHECK (result.alsoUsing.empty());
}

TEST_CASE ("The keys every program shares cannot be given away", "[shortcuts]")
{
    const Defaults defaults;

    for (const auto& key : { KeyPress (KeyPress::spaceKey), KeyPress (KeyPress::deleteKey), KeyPress (KeyPress::leftKey),
                             KeyPress (KeyPress::upKey, shift, 0), KeyPress ('z', cmd, 0), KeyPress ('v', cmd, 0), KeyPress() })
    {
        CHECK_FALSE (shortcuts::assign (Command::record, key).accepted);
        CHECK (shortcuts::keyFor (Command::record) == KeyPress ('r', cmd, 0));
    }
}

TEST_CASE ("The zoom keys answer to their signs wherever the layout has them", "[shortcuts]")
{
    const Defaults defaults;

    // "=" on a Japanese keyboard: the Mac names the key by what it types,
    // Windows by what it types without Shift.
    for (const auto& key : { KeyPress ('=', 0, '='), KeyPress ('=', shift, '='), KeyPress ('-', shift, '='),
                             KeyPress ('=', shift, '+'), KeyPress (KeyPress::numberPadAdd, 0, '+') })
    {
        INFO (key.getTextDescriptionWithIcons());
        CHECK (shortcuts::matches (key, Command::zoomIn));
        CHECK_FALSE (shortcuts::matches (key, Command::zoomOut));
    }

    CHECK (shortcuts::matches (KeyPress ('-', 0, '-'), Command::zoomOut));
    CHECK (shortcuts::matches (KeyPress (KeyPress::numberPadSubtract, 0, '-'), Command::zoomOut));
    CHECK_FALSE (shortcuts::matches (KeyPress ('=', cmd, '='), Command::zoomIn));

    // Not once that key, or the zoom, is something else's.
    shortcuts::assign (Command::paintTool, KeyPress ('-', shift, '='));
    CHECK_FALSE (shortcuts::matches (KeyPress ('-', shift, '='), Command::zoomIn));
    shortcuts::assign (Command::zoomIn, KeyPress (']'));
    CHECK_FALSE (shortcuts::matches (KeyPress ('=', shift, '='), Command::zoomIn));
}

TEST_CASE ("What was changed comes back from the settings file, and only that is kept", "[shortcuts]")
{
    const Defaults defaults;
    SettingsFile settings;
    shortcuts::attachTo (&settings.file);

    const std::vector<std::pair<Command, KeyPress>> changes {
        { Command::record, { KeyPress::F5Key, 0, 0 } }, { Command::exportSong, { 'e', cmd | alt, 0 } },
        { Command::zoomIn, { ']', 0, 0 } }, { Command::zoomOut, { '.', shift, 0 } }, { Command::reference, { '/', 0, 0 } } };

    for (const auto& [command, key] : changes)
        REQUIRE (shortcuts::assign (command, key).accepted);

    shortcuts::clear (Command::analyzer);

    selection::KeyAssignment drag;
    drag.give (selection::Job::copy, selection::Key::shift);
    shortcuts::setKeyAssignment (drag);
    shortcuts::setEdgeResizesPattern (false);
    const KeyScrolling scrolling { KeyScrolling::Step::sixteenth, KeyScrolling::Acceleration::strong };
    shortcuts::setKeyScrolling (scrolling);

    // Another launch.
    Defaults::reset();
    REQUIRE (shortcuts::matches (KeyPress ('r', cmd, 0), Command::record));
    shortcuts::attachTo (&settings.file);

    for (const auto& [command, key] : changes)
        CHECK (shortcuts::matches (key, command));

    CHECK_FALSE (shortcuts::keyFor (Command::analyzer).isValid());
    CHECK (shortcuts::matches (KeyPress ('b', cmd, 0), Command::browser));
    CHECK (selection::assignment() == drag);
    CHECK_FALSE (shortcuts::edgeResizesPattern());
    CHECK (shortcuts::keyScrolling() == scrolling);

    shortcuts::restoreDefaults();
    CHECK (shortcuts::keyScrolling() == KeyScrolling());
    CHECK (settings.file.getAllProperties().size() == 0);
}

TEST_CASE ("A settings file edited into nonsense falls back to the defaults", "[shortcuts]")
{
    const Defaults defaults;
    SettingsFile settings;
    settings.file.setValue ("shortcut.record", "spacebar");
    settings.file.setValue ("dragKeys", "Cmd Cmd Shift");
    settings.file.setValue ("scrollKeyStep", 0);
    settings.file.setValue ("scrollKeyAcceleration", 99);
    shortcuts::attachTo (&settings.file);

    CHECK (shortcuts::matches (KeyPress ('r', cmd, 0), Command::record));
    CHECK (selection::assignment() == selection::KeyAssignment());
    CHECK (shortcuts::keyScrolling() == KeyScrolling());
}

TEST_CASE ("Scroll presses go further the faster they come, up to what was set", "[shortcuts]")
{
    using Acceleration = KeyScrolling::Acceleration;
    constexpr int view = 1600;

    for (const auto acceleration : { Acceleration::none, Acceleration::gentle, Acceleration::strong })
    {
        const KeyScrolling settings { KeyScrolling::Step::sixteenth, acceleration };
        const int most = 100 * (int) acceleration;
        KeyScroll run;
        std::uint32_t now = 0xffffff00u;   // the counter wraps on the way
        const auto after = [&] (std::uint32_t gap, int way = 1)
        {
            now += gap;
            return run.press (settings, way, 0, view, now);
        };

        INFO ("up to " << (int) acceleration);
        CHECK (after (0) == 100);

        // Turned slowly, each is a single step.
        for (int i = 0; i < 5; ++i)
            CHECK (after (200) == 100);

        // Spun, it never shrinks, and gets to the most and no further.
        int last = 100;

        for (int i = 0; i < 12; ++i)
        {
            const int distance = after (20);
            CHECK (distance >= last);
            CHECK (distance <= most);
            last = distance;
        }

        CHECK (last == most);

        // Slower is shorter; back the other way, or after a rest, starts over.
        if (acceleration != Acceleration::none)
            CHECK (after (100) < most);

        CHECK (after (20, -1) == 100);
        after (20, -1);
        CHECK (after (500, -1) == 100);
    }

    // A view too small for its part still moves.
    CHECK (KeyScroll().press ({ KeyScrolling::Step::sixteenth, Acceleration::none }, 0, 1, 3, 0) == 1);
}

TEST_CASE ("Dealing a drag key out swaps the two jobs", "[shortcuts]")
{
    const Defaults defaults;
    using selection::Job;
    using selection::Key;

    for (auto first : { Key::command, Key::alt, Key::shift })
        for (auto second : { Key::command, Key::alt, Key::shift })
        {
            selection::KeyAssignment a;
            a.give (Job::copy, first);
            a.give (Job::ignoreGrid, second);
            CHECK (a.ignoreGrid == second);
            CHECK (a.copy != a.ignoreGrid);
            CHECK (a.copy != a.selectTool);
            CHECK (a.ignoreGrid != a.selectTool);
        }

    selection::KeyAssignment a;
    a.give (Job::copy, Key::alt);
    shortcuts::setKeyAssignment (a);

    CHECK (selection::isDuplicateModifier (alt));
    CHECK (selection::isSnapOverrideModifier (cmd));
    CHECK_FALSE (selection::isSnapOverrideModifier (selection::withoutCommandKey (cmd)));

    // A drag of a selected item with the grid key held must not deselect it.
    CHECK_FALSE (selection::isExtendModifier (cmd));
    CHECK (shortcuts::edgeDragResizesPattern (cmd));
    CHECK_FALSE (shortcuts::edgeDragResizesPattern (alt));
}

TEST_CASE ("Texts name the keys as they are now", "[shortcuts]")
{
    const Defaults defaults;
    CHECK (shortcuts::fill ("Draw (<drawTool>)") == "Draw (D)");
    CHECK (shortcuts::fill ("<selectKey>") == "Shift");
    CHECK (shortcuts::spell (shortcuts::keyFor (Command::scrollLeft)) == "Alt+Left");

    shortcuts::assign (Command::drawTool, KeyPress ('p'));
    CHECK (shortcuts::fill ("Draw (<drawTool>)") == "Draw (P)");

    bool missing = false;
    CHECK (shortcuts::fill ("<pitchTool>", &missing) == "-");
    CHECK (missing);

    // Not ours: left for whoever put it there.
    CHECK (shortcuts::fill ("Remove cut <n>") == "Remove cut <n>");
}

TEST_CASE ("The piano roll scrolls and zooms from the keyboard, with notes selected too", "[shortcuts]")
{
    const Defaults defaults;
    juce::UndoManager um;
    auto song = model::Song::create ("Keys");
    auto generator = song.addGenerator ("S", model::Generator::bassModelType, &um);
    auto pattern = generator.createPattern (&um, 64.0);
    const auto note = pattern.addNote (60, 0.0, 1.0, 100, &um);
    PianoRollComponent roll (um);
    juce::Viewport viewport;
    viewport.setViewedComponent (&roll, false);
    viewport.setSize (400, 200);
    roll.setPattern (pattern);
    roll.selectOnly (note);
    viewport.setViewPosition (0, 0);
    const auto before = song.state.createCopy();

    REQUIRE (roll.keyPressed (KeyPress (KeyPress::rightKey, alt, 0)));
    CHECK (viewport.getViewPosition() == juce::Point<int> (viewport.getViewWidth() / 4, 0));
    REQUIRE (roll.keyPressed (KeyPress (KeyPress::downKey, alt, 0)));
    CHECK (viewport.getViewPositionY() == viewport.getViewHeight() / 4);

    // At the edge the key is still the roll's.
    for (int i = 0; i < 3; ++i)
    {
        CHECK (roll.keyPressed (KeyPress (KeyPress::leftKey, alt, 0)));
        CHECK (roll.keyPressed (KeyPress (KeyPress::upKey, alt, 0)));
    }

    CHECK (viewport.getViewPosition().isOrigin());

    int remembered = 0;
    roll.onRowZoomChanged = [&remembered] { ++remembered; };
    const auto rows = roll.getRowZoom();
    CHECK (roll.keyPressed (KeyPress (KeyPress::upKey, alt | shift, 0)));
    CHECK (roll.getRowZoom() > rows);
    CHECK (roll.keyPressed (KeyPress (KeyPress::downKey, alt | shift, 0)));
    CHECK (std::abs (roll.getRowZoom() - rows) < 1.0e-6);
    CHECK (remembered == 2);

    // Rows with text on them stop at their own size: every press past it is
    // nothing, and the first the other way shows.
    roll.setDrumMap ({ { 36, {} } });
    roll.setRowZoom (1.0);
    const auto shortest = roll.getHeight();

    for (int i = 0; i < 4; ++i)
        CHECK (roll.keyPressed (KeyPress (KeyPress::downKey, alt | shift, 0)));

    CHECK (roll.getHeight() == shortest);
    CHECK (roll.keyPressed (KeyPress (KeyPress::upKey, alt | shift, 0)));
    CHECK (roll.getHeight() > shortest);

    // The same from a height kept from pitch rows, which go lower; and just
    // looking at a drum pattern does not lose that height.
    roll.setRowZoom (PianoRollComponent::minRowZoom);
    CHECK (roll.keyPressed (KeyPress (KeyPress::downKey, alt | shift, 0)));
    CHECK (std::abs (roll.getRowZoom() - PianoRollComponent::minRowZoom) < 1.0e-6);
    CHECK (roll.keyPressed (KeyPress (KeyPress::upKey, alt | shift, 0)));
    CHECK (roll.getHeight() > shortest);
    roll.setDrumMap ({});
    roll.setRowZoom (rows);

    // As far as was set.
    shortcuts::setKeyScrolling ({ KeyScrolling::Step::half, KeyScrolling::Acceleration::none });
    CHECK (roll.keyPressed (KeyPress (KeyPress::rightKey, alt, 0)));
    CHECK (viewport.getViewPositionX() == viewport.getViewWidth() / 2);
    viewport.setViewPosition (0, 0);

    // A single key, as a pad's button sends one.
    REQUIRE (shortcuts::assign (Command::scrollRight, KeyPress (KeyPress::pageDownKey)).accepted);
    CHECK (roll.handleViewKey (KeyPress (KeyPress::pageDownKey)));
    CHECK (viewport.getViewPositionX() > 0);

    CHECK (song.state.isEquivalentTo (before));
    CHECK_FALSE (roll.handleViewKey (KeyPress (KeyPress::upKey)));
    viewport.setViewedComponent (nullptr, false);
}

TEST_CASE ("The piano roll answers to the changed keys", "[shortcuts]")
{
    const Defaults defaults;
    juce::UndoManager um;
    auto song = model::Song::create ("Keys");
    auto generator = song.addGenerator ("S", model::Generator::bassModelType, &um);
    PianoRollComponent roll (um);
    roll.setPattern (generator.createPattern (&um, 4.0));

    using Tool = PianoRollComponent::Tool;
    REQUIRE (roll.keyPressed (KeyPress ('e')));
    CHECK (roll.getTool() == Tool::select);

    shortcuts::assign (Command::drawTool, KeyPress ('p'));
    CHECK_FALSE (roll.keyPressed (KeyPress ('d')));
    CHECK (roll.getTool() == Tool::select);
    CHECK (roll.keyPressed (KeyPress ('p')));
    CHECK (roll.getTool() == Tool::draw);
}

TEST_CASE ("A double click on empty grid adds a note with the select tool, in one undo", "[shortcuts]")
{
    const Defaults defaults;
    juce::UndoManager um;
    auto song = model::Song::create ("Click");
    auto generator = song.addGenerator ("S", model::Generator::bassModelType, &um);
    auto pattern = generator.createPattern (&um, 4.0);
    PianoRollComponent roll (um);
    roll.setPattern (pattern);

    const juce::Point<float> spot { roll.beatToX (1.1), 200.0f };

    // With the draw tool the click has already added one.
    roll.setTool (PianoRollComponent::Tool::draw);
    roll.mouseDoubleClick (doubleClickAt (roll, spot));
    CHECK (pattern.getNumNotes() == 0);

    roll.setTool (PianoRollComponent::Tool::select);
    roll.mouseDoubleClick (doubleClickAt (roll, spot, juce::ModifierKeys::rightButtonModifier));
    CHECK (pattern.getNumNotes() == 0);

    roll.mouseDoubleClick (doubleClickAt (roll, spot));
    REQUIRE (pattern.getNumNotes() == 1);
    CHECK (pattern.getNote (0).getStart() == 1.0);
    CHECK (roll.getNumSelectedNotes() == 1);

    // On the note itself it is not another one.
    roll.mouseDoubleClick (doubleClickAt (roll, spot));
    CHECK (pattern.getNumNotes() == 1);

    um.undo();
    CHECK (pattern.getNumNotes() == 0);
}

TEST_CASE ("What a finger does is kept in the settings file, and a value it does not know is the default", "[shortcuts]")
{
    using namespace carve::app::touchsettings;
    SettingsFile settings;
    const Settings changed { PenDrag::range, Hold::menu, PencilDrag::draw, PencilTap::undo };

    attachTo (&settings.file);
    CHECK (current() == Settings());
    set (changed);
    attachTo (nullptr);
    set ({});   // which the file does not hear of
    attachTo (&settings.file);
    CHECK (current() == changed);

    settings.file.setValue ("touchPenDrag", "from a newer version");
    attachTo (&settings.file);
    CHECK (current() == Settings { PenDrag::view, Hold::menu, PencilDrag::draw, PencilTap::undo });

    // Nothing is kept of the defaults.
    set ({});
    CHECK (settings.file.getAllProperties().size() == 0);
    attachTo (nullptr);
}
