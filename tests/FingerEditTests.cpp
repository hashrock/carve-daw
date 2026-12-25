// What one finger on the piano roll or the playlist means (app/FingerEdit.h):
// each row of the table in docs/GUIDE.md, and whatever order things come in.

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include <vector>

#include "app/FingerEdit.h"
#include "app/TouchSettings.h"

using carve::app::gestures::FingerEdit;
using On = FingerEdit::On;
using Does = FingerEdit::Does;
using namespace carve::app::touchsettings;

namespace
{
Does dragged (On on, Does otherwise = Does::scroll)
{
    FingerEdit edit;
    edit.press (on, { otherwise }, true);
    return edit.movedOff();
}

} // namespace

TEST_CASE ("A drag moves the view, and only what is selected", "[finger-edit]")
{
    CHECK (dragged (On::empty) == Does::scroll);
    CHECK (dragged (On::item) == Does::scroll);
    CHECK (dragged (On::selected) == Does::move);

    // A pencil, and the select tool.
    for (const auto otherwise : { Does::draw, Does::band })
    {
        CHECK (dragged (On::empty, otherwise) == otherwise);
        CHECK (dragged (On::item, otherwise) == otherwise);
        CHECK (dragged (On::selected, otherwise) == Does::move);
    }
}

TEST_CASE ("Held still, what is under the finger goes, and empty grid is a range or a menu", "[finger-edit]")
{
    FingerEdit edit;

    // Gone at once; the finger means nothing more, whatever it does.
    for (const auto on : { On::item, On::selected })
    {
        edit.press (on, {}, true);
        CHECK (edit.heldStill (true) == Does::erase);
        CHECK (edit.isDown());
        CHECK (edit.movedOff() == Does::nothing);
        CHECK (edit.lift() == Does::nothing);
        CHECK (! edit.isDown());
    }

    // Beside something selected, near enough to drag it: that is not on it.
    for (const auto on : { On::empty, On::selected })
    {
        edit.press (on, {}, true);
        CHECK (edit.heldStill (false) == Does::hold);
        CHECK (edit.movedOff() == Does::band);
        edit.lift();

        edit.press (on, {}, false);
        edit.heldStill (false);
        CHECK (edit.lift() == Does::menu);
    }
}

TEST_CASE ("Set to ask, something held is as empty grid is: a menu, or a range", "[finger-edit]")
{
    FingerEdit edit;

    for (const auto on : { On::item, On::selected })
    {
        edit.press (on, { Does::scroll, true }, false);
        CHECK (edit.heldStill (true) == Does::hold);
        CHECK (edit.lift() == Does::menu);

        edit.press (on, { Does::scroll, true }, false);
        edit.heldStill (true);
        CHECK (edit.movedOff() == Does::band);
        edit.lift();
    }
}

TEST_CASE ("What each setting makes of a drag", "[finger-edit]")
{
    const auto finger = [] (PenDrag pen, bool selectTool) { return meaningOf ({ pen }, selectTool, false).drag; };
    CHECK (finger (PenDrag::view, false) == Does::scroll);
    CHECK (finger (PenDrag::draw, false) == Does::draw);
    CHECK (finger (PenDrag::range, false) == Does::band);

    // The select tool picks a range, whatever the pen does.
    for (const auto pen : { PenDrag::view, PenDrag::draw, PenDrag::range })
        CHECK (finger (pen, true) == Does::band);

    const auto pencil = [] (PencilDrag drag, bool selectTool) { return meaningOf ({ PenDrag::view, Hold::deletes, drag }, selectTool, true).drag; };
    CHECK (pencil (PencilDrag::tool, false) == Does::draw);
    CHECK (pencil (PencilDrag::tool, true) == Does::band);
    CHECK (pencil (PencilDrag::draw, false) == Does::draw);
    CHECK (pencil (PencilDrag::draw, true) == Does::draw);
    CHECK (pencil (PencilDrag::finger, false) == Does::scroll);
    CHECK (pencil (PencilDrag::finger, true) == Does::band);
}

TEST_CASE ("What a double tap on the pencil comes to", "[finger-edit]")
{
    const auto tap = [] (PencilTap set, SystemTap byDefault) { Settings s; s.pencilTap = set; return tapMeaning (s, byDefault); };
    CHECK (tap (PencilTap::system, SystemTap::nothing) == TapDoes::nothing);
    CHECK (tap (PencilTap::system, SystemTap::eraser) == TapDoes::swapEraser);
    CHECK (tap (PencilTap::system, SystemTap::previousTool) == TapDoes::swapTools);

    // Set here, the system's is not asked.
    for (const auto byDefault : { SystemTap::nothing, SystemTap::eraser, SystemTap::previousTool })
    {
        CHECK (tap (PencilTap::select, byDefault) == TapDoes::swapTools);
        CHECK (tap (PencilTap::eraser, byDefault) == TapDoes::swapEraser);
        CHECK (tap (PencilTap::undo, byDefault) == TapDoes::undo);
        CHECK (tap (PencilTap::nothing, byDefault) == TapDoes::nothing);
    }
}

TEST_CASE ("A finger that lifts where it was taps", "[finger-edit]")
{
    FingerEdit edit;

    for (const auto on : { On::empty, On::item, On::selected })
    {
        edit.press (on, {}, false);
        CHECK (edit.lift() == Does::tap);
    }
}

TEST_CASE ("An edit waits for a second finger, the view does not", "[finger-edit]")
{
    FingerEdit edit;
    edit.press (On::selected, {}, false);
    CHECK (edit.movedOff() == Does::nothing);
    CHECK (! edit.isEditing());
    CHECK (edit.waited() == Does::move);
    CHECK (edit.isEditing());
    CHECK (edit.lift() == Does::nothing);

    // Over before the wait: all of it at once.
    edit.press (On::selected, {}, false);
    edit.movedOff();
    CHECK (edit.lift() == Does::move);

    edit.press (On::empty, {}, false);
    CHECK (edit.movedOff() == Does::scroll);
    CHECK (edit.waited() == Does::nothing);
}

TEST_CASE ("Whatever order things come in, nothing is edited that was not picked out", "[finger-edit]")
{
    const bool ok = rc::check ("no order of events edits what was not picked out", []
    {
        FingerEdit edit;

        for (int press = 0; press < 4; ++press)
        {
            const auto on = *rc::gen::element (On::empty, On::item, On::selected);
            const bool over = on == On::item || (on == On::selected && *rc::gen::arbitrary<bool>());
            const Settings settings { *rc::gen::element (PenDrag::view, PenDrag::draw, PenDrag::range),
                                      *rc::gen::element (Hold::deletes, Hold::menu),
                                      *rc::gen::element (PencilDrag::tool, PencilDrag::draw, PencilDrag::finger) };
            const bool pencil = *rc::gen::arbitrary<bool>();
            const auto meaning = meaningOf (settings, *rc::gen::arbitrary<bool>(), pencil);
            const auto otherwise = meaning.drag;
            edit.press (on, meaning, pencil);

            bool held = false, gone = false, alone = pencil, cancelled = false;
            int begun = 0;

            const auto check = [&] (Does does)
            {
                RC_ASSERT (! (cancelled || gone) || does == Does::nothing);

                if (does == Does::move)
                    RC_ASSERT (on == On::selected && ! held);
                if (does == Does::band)
                    RC_ASSERT (held || (otherwise == Does::band && on != On::selected));
                if (does == Does::draw)
                    RC_ASSERT (otherwise == Does::draw && ! held && on != On::selected);
                if (does == Does::menu)
                    RC_ASSERT (held);
                if (does == Does::tap)
                    RC_ASSERT (! held && begun == 0);

                begun += FingerEdit::isEdit (does) || does == Does::scroll;
                RC_ASSERT (begun <= 1);
            };

            for (const auto event : *rc::gen::container<std::vector<int>> (rc::gen::inRange (0, 8)))
            {
                if (event < 3)
                {
                    const auto does = edit.movedOff();
                    RC_ASSERT (alone || held || ! FingerEdit::isEdit (does));
                    check (does);
                }
                else if (event < 5)
                {
                    const auto does = edit.waited();
                    alone = true;
                    check (does);
                }
                else if (event < 7)
                {
                    const auto does = edit.heldStill (over);
                    RC_ASSERT (! (cancelled || gone) || does == Does::nothing);
                    RC_ASSERT (does != Does::erase || (over && begun == 0 && ! held && settings.hold == Hold::deletes));
                    held = held || does == Does::hold;
                    gone = gone || does == Does::erase;
                }
                else
                {
                    edit.cancel();
                    cancelled = true;
                }
            }

            check (edit.lift());
            RC_ASSERT (! edit.isDown());
        }
    });

    CHECK (ok);
}
