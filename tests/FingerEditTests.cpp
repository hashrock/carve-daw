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
Does dragged (On on, bool draws = false)
{
    FingerEdit edit;
    edit.press (on, draws, true);
    return edit.movedOff();
}

Does heldThenDragged (On on)
{
    FingerEdit edit;
    edit.press (on, false, true);
    CHECK (edit.heldStill() == Does::hold);
    return edit.movedOff();
}
} // namespace

TEST_CASE ("A drag moves the view, and only what is selected", "[finger-edit]")
{
    CHECK (dragged (On::empty) == Does::scroll);
    CHECK (dragged (On::item) == Does::scroll);
    CHECK (dragged (On::selected) == Does::move);
    CHECK (dragged (On::grip) == Does::stretch);

    // With the switch on, or a pencil.
    CHECK (dragged (On::empty, true) == Does::draw);
    CHECK (dragged (On::item, true) == Does::draw);
    CHECK (dragged (On::selected, true) == Does::move);
}

TEST_CASE ("Held first, a drag picks up what was not selected, or a range", "[finger-edit]")
{
    CHECK (heldThenDragged (On::empty) == Does::band);
    CHECK (heldThenDragged (On::item) == Does::move);
    CHECK (heldThenDragged (On::selected) == Does::move);

    // The grip has no menu: held or not it is dragged.
    FingerEdit edit;
    edit.press (On::grip, false, true);
    CHECK (edit.heldStill() == Does::nothing);
    CHECK (edit.movedOff() == Does::stretch);

    // Nor does it tap what lies under the grip, let go of after that long.
    edit.press (On::grip, false, true);
    CHECK (edit.lift() == Does::tap);
    edit.press (On::grip, false, true);
    edit.heldStill();
    CHECK (edit.lift() == Does::nothing);
}

TEST_CASE ("A finger that lifts where it was taps, or opens the menu it was held for", "[finger-edit]")
{
    FingerEdit edit;
    edit.press (On::empty, false, false);
    CHECK (edit.lift() == Does::tap);

    edit.press (On::item, false, false);
    edit.heldStill();
    CHECK (edit.lift() == Does::menu);
}

TEST_CASE ("An edit waits for a second finger, the view does not", "[finger-edit]")
{
    FingerEdit edit;
    edit.press (On::selected, false, false);
    CHECK (edit.movedOff() == Does::nothing);
    CHECK (! edit.isEditing());
    CHECK (edit.waited() == Does::move);
    CHECK (edit.isEditing());
    CHECK (edit.lift() == Does::nothing);

    // Over before the wait: all of it at once.
    edit.press (On::selected, false, false);
    edit.movedOff();
    CHECK (edit.lift() == Does::move);

    edit.press (On::empty, false, false);
    CHECK (edit.movedOff() == Does::scroll);
    CHECK (edit.waited() == Does::nothing);
}

TEST_CASE ("A range asked for is the next drag's, and no later one's", "[finger-edit]")
{
    FingerEdit edit;
    edit.pickRangeNext();
    edit.press (On::selected, false, true);
    CHECK (edit.movedOff() == Does::band);
    edit.lift();
    edit.press (On::empty, false, true);
    CHECK (edit.movedOff() == Does::scroll);
}

TEST_CASE ("Whatever order things come in, nothing is edited that was not picked out", "[finger-edit]")
{
    const bool ok = rc::check ("no order of events edits what was not picked out", []
    {
        FingerEdit edit;

        for (int press = 0; press < 4; ++press)
        {
            const auto on = *rc::gen::element (On::empty, On::item, On::selected, On::grip);
            const bool draws = *rc::gen::arbitrary<bool>(), pencil = *rc::gen::arbitrary<bool>();
            edit.press (on, draws, pencil);

            bool held = false, alone = pencil, cancelled = false;
            int begun = 0;

            const auto check = [&] (Does does)
            {
                RC_ASSERT (! cancelled || does == Does::nothing);

                if (does == Does::move)
                    RC_ASSERT (on == On::selected || (held && on == On::item));
                if (does == Does::stretch)
                    RC_ASSERT (on == On::grip);
                if (does == Does::band)
                    RC_ASSERT (held && on == On::empty);
                if (does == Does::draw)
                    RC_ASSERT (draws && ! held && (on == On::empty || on == On::item));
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
                    const auto does = edit.heldStill();
                    held = held || does == Does::hold || (on == On::grip && begun == 0 && ! cancelled);
                    RC_ASSERT (! cancelled || does == Does::nothing);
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
