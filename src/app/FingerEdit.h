#pragma once

// What one finger on the piano roll or the playlist means.
//
// A mouse aims and has two buttons; a finger covers what it is on and has
// neither, and a phone's screen shows little enough that it has to be moved
// all the time. So only what is selected moves under a finger. A drag that
// starts on anything else moves the view with the pen, and picks a range with
// the select tool. A tap selects what is there, and beside it the pen puts
// something new down; holding still on a thing
// deletes it, there and then. Nothing asks first or stands in the way of the
// next tap: undo is the way back. Held on empty grid there is a menu, or,
// dragged on from there, a range.
//
// Only the deciding is here, told of the press, its moving and lifting and the
// time by OneFinger (OneFinger.h), and free of JUCE so the tests can play any
// order of them at it. See tests/FingerEditTests.cpp and spec/touch.qnt.

namespace carve::app::gestures
{

class FingerEdit
{
public:
    // What the finger came down on, for a drag.
    enum class On { empty, item, selected };

    // What that turned out to mean. `scroll` changes the view alone; `tap`,
    // `move`, `band` and `draw` are the editor's to carry out, and so is
    // `erase`, of what is under a finger held still; `hold` is one held that
    // erases nothing, and `menu` is that finger lifted.
    enum class Does { nothing, tap, erase, hold, menu, scroll, move, band, draw };

    static constexpr bool isEdit (Does does)
    {
        return does == Does::move || does == Does::band || does == Does::draw;
    }

    // What the tool and the settings have to say (TouchSettings.h): what a
    // drag does that starts on nothing selected -- scroll, band or draw --
    // and whether something held still gets the menu instead of going.
    struct Meaning
    {
        Does drag = Does::scroll;
        bool holdAsks = false;
    };

    // `alone`: there is no second finger to wait for.
    void press (On where, Meaning whatItMeans, bool alone)
    {
        on = where;
        meaning = whatItMeans;
        isAlone = alone;
        phase = Phase::pressed;
        doing = Does::nothing;
    }

    // It has moved too far to be a tap or to be held still.
    Does movedOff()
    {
        if (phase == Phase::pressed)
        {
            phase = Phase::moving;
            doing = dragMeaning();
        }
        else if (phase == Phase::held)
        {
            phase = Phase::moving;
            isAlone = true;
            doing = Does::band;
        }
        else
        {
            return Does::nothing;
        }

        return started();
    }

    // The wait for a second finger is over. An edit that was held up by it
    // begins; moving the view never waits, a second finger only carries on
    // with it.
    Does waited()
    {
        if (isAlone)
            return Does::nothing;

        isAlone = true;
        return phase == Phase::moving && isEdit (doing) ? doing : Does::nothing;
    }

    // Held still for the length of a long press; `overItem`: on something as
    // it is drawn, which is less than a drag has hold of. What was there is
    // gone then, and the finger means nothing more until it lifts; or it is
    // as on empty grid, a menu where it lifts and a range where it drags.
    Does heldStill (bool overItem)
    {
        if (phase != Phase::pressed)
            return Does::nothing;

        const bool erases = overItem && ! meaning.holdAsks;
        phase = erases ? Phase::spent : Phase::held;
        return erases ? Does::erase : Does::hold;
    }

    // An edit lifted before the wait was over has not begun: it is returned
    // here, for all of it to be done at once.
    Does lift()
    {
        const auto was = phase;
        const auto pending = was == Phase::moving && isEdit (doing) && ! isAlone;
        phase = Phase::none;

        if (was == Phase::pressed)
            return Does::tap;

        if (was == Phase::held)
            return Does::menu;

        return pending ? doing : Does::nothing;
    }

    // A second finger, or another song: what was begun is over.
    void cancel()  { phase = Phase::none; }

    bool isDown() const       { return phase != Phase::none; }
    bool isHeld() const       { return phase == Phase::held; }
    bool isStill() const      { return phase == Phase::pressed; }
    bool isSpent() const      { return phase == Phase::spent; }
    bool isScrolling() const  { return phase == Phase::moving && doing == Does::scroll; }
    bool isEditing() const    { return phase == Phase::moving && isEdit (doing) && isAlone; }

    // The edit under way, while isEditing.
    Does whatItDoes() const   { return doing; }

private:
    enum class Phase { none, pressed, held, spent, moving };

    Does dragMeaning() const  { return on == On::selected ? Does::move : meaning.drag; }

    Does started() const  { return isAlone || doing == Does::scroll ? doing : Does::nothing; }

    Phase phase = Phase::none;
    On on = On::empty;
    Meaning meaning;
    Does doing = Does::nothing;
    bool isAlone = false;
};

} // namespace carve::app::gestures
