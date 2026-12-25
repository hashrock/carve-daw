#pragma once

// What one finger on the piano roll or the playlist means.
//
// A mouse aims and has two buttons; a finger covers what it is on and has
// neither, and a phone's screen shows little enough that it has to be moved
// all the time. So nothing changes that is not selected first: a drag that
// starts on empty grid, or on a note or clip that is not selected, moves the
// view, and only what is selected moves under the finger. A tap puts
// something new down or selects what is there, and holding still opens its
// menu -- or, dragged on from there, picks up what was not selected, or a
// range of the empty grid.
//
// Only the deciding is here, told of the press, its moving and lifting and the
// time by OneFinger (OneFinger.h), and free of JUCE so the tests can play any
// order of them at it. See tests/FingerEditTests.cpp and spec/touch.qnt.

namespace carve::app::gestures
{

class FingerEdit
{
public:
    // What the finger came down on. The grip is the edge of something
    // selected that sets its length.
    enum class On { empty, item, selected, grip };

    // What that turned out to mean. `scroll` changes the view alone; `tap`,
    // `move`, `stretch`, `band` and `draw` are the editor's to carry out;
    // `hold` picks out what is under a finger held still, and `menu` is that
    // finger lifted.
    enum class Does { nothing, tap, hold, menu, scroll, move, stretch, band, draw };

    static constexpr bool isEdit (Does does)
    {
        return does == Does::move || does == Does::stretch || does == Does::band || does == Does::draw;
    }

    // `draws`: dragging lays things down, the switch in the toolbar being on
    // or this being a pencil. `alone`: there is no second finger to wait for.
    void press (On where, bool draws, bool alone)
    {
        on = where;
        drawing = draws;
        isAlone = alone;
        phase = Phase::pressed;
        doing = Does::nothing;
        band = rangeNext;
        rangeNext = false;
        hasRested = false;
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
            // Picked out by the hold, so it moves as if it had been selected.
            phase = Phase::moving;
            isAlone = true;
            doing = on == On::empty ? Does::band : Does::move;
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

    // Held still for the length of a long press.
    Does heldStill()
    {
        if (phase != Phase::pressed)
            return Does::nothing;

        // The grip is a thing to drag: a finger resting on it before it does
        // is not asking for a menu. Nor is it tapping what lies under it any
        // more, if it lifts after all.
        if (on == On::grip)
        {
            hasRested = true;
            return Does::nothing;
        }

        phase = Phase::held;
        return Does::hold;
    }

    // An edit lifted before the wait was over has not begun: it is returned
    // here, for all of it to be done at once.
    Does lift()
    {
        const auto was = phase;
        const auto pending = was == Phase::moving && isEdit (doing) && ! isAlone;
        phase = Phase::none;

        if (was == Phase::pressed)
            return hasRested ? Does::nothing : Does::tap;

        if (was == Phase::held)
            return Does::menu;

        return pending ? doing : Does::nothing;
    }

    // A second finger, or another song: what was begun is over.
    void cancel()  { phase = Phase::none; }

    bool isDown() const       { return phase != Phase::none; }
    bool isHeld() const       { return phase == Phase::held; }
    bool isStill() const      { return phase == Phase::pressed; }
    bool isScrolling() const  { return phase == Phase::moving && doing == Does::scroll; }
    bool isEditing() const    { return phase == Phase::moving && isEdit (doing) && isAlone; }

    // The edit under way, while isEditing.
    Does whatItDoes() const   { return doing; }

    // The next drag picks a range, wherever it starts: asked for in a menu.
    void pickRangeNext()      { rangeNext = true; }

private:
    enum class Phase { none, pressed, held, moving };

    Does dragMeaning() const
    {
        if (band)               return Does::band;
        if (on == On::grip)     return Does::stretch;
        if (on == On::selected) return Does::move;
        return drawing ? Does::draw : Does::scroll;
    }

    Does started() const  { return isAlone || doing == Does::scroll ? doing : Does::nothing; }

    Phase phase = Phase::none;
    On on = On::empty;
    Does doing = Does::nothing;
    bool drawing = false, isAlone = false, band = false, rangeNext = false, hasRested = false;
};

} // namespace carve::app::gestures
