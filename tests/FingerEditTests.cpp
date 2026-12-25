// What one finger on the piano roll or the playlist means (app/FingerEdit.h):
// each row of the table in docs/GUIDE.md, and whatever order things come in.

#include <catch2/catch_test_macros.hpp>
#include <rapidcheck.h>

#include <vector>

#include "app/FingerEdit.h"

using carve::app::gestures::FingerEdit;
using On = FingerEdit::On;
using Does = FingerEdit::Does;

namespace
{
Does dragged (On on, Does otherwise = Does::scroll)
{
    FingerEdit edit;
    edit.press (on, otherwise, true);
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
        edit.press (on, Does::scroll, true);
        CHECK (edit.heldStill (true) == Does::erase);
        CHECK (edit.isDown());
        CHECK (edit.movedOff() == Does::nothing);
        CHECK (edit.lift() == Does::nothing);
        CHECK (! edit.isDown());
    }

    // Beside something selected, near enough to drag it: that is not on it.
    for (const auto on : { On::empty, On::selected })
    {
        edit.press (on, Does::scroll, true);
        CHECK (edit.heldStill (false) == Does::hold);
        CHECK (edit.movedOff() == Does::band);
        edit.lift();

        edit.press (on, Does::scroll, false);
        edit.heldStill (false);
        CHECK (edit.lift() == Does::menu);
    }
}

TEST_CASE ("A finger that lifts where it was taps", "[finger-edit]")
{
    FingerEdit edit;

    for (const auto on : { On::empty, On::item, On::selected })
    {
        edit.press (on, Does::scroll, false);
        CHECK (edit.lift() == Does::tap);
    }
}

TEST_CASE ("An edit waits for a second finger, the view does not", "[finger-edit]")
{
    FingerEdit edit;
    edit.press (On::selected, Does::scroll, false);
    CHECK (edit.movedOff() == Does::nothing);
    CHECK (! edit.isEditing());
    CHECK (edit.waited() == Does::move);
    CHECK (edit.isEditing());
    CHECK (edit.lift() == Does::nothing);

    // Over before the wait: all of it at once.
    edit.press (On::selected, Does::scroll, false);
    edit.movedOff();
    CHECK (edit.lift() == Does::move);

    edit.press (On::empty, Does::scroll, false);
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
            const auto otherwise = *rc::gen::element (Does::scroll, Does::band, Does::draw);
            const bool pencil = *rc::gen::arbitrary<bool>();
            edit.press (on, otherwise, pencil);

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
                    RC_ASSERT (does != Does::erase || (over && begun == 0 && ! held));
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
