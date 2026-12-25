// Two fingers on the piano roll and the playlist: they scroll and zoom, and
// the one that lands first leaves nothing behind -- no note, no sound, nothing
// to undo or redo. Played in as the touches arrive, one event at a time.

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <vector>

#include "ManualGestureClock.h"
#include "MessagePump.h"
#include "app/PianoRollComponent.h"
#include "app/PlaylistComponent.h"
#include "app/TouchUi.h"

using namespace carve;

namespace
{
// Time goes by only here, on the test's own clock.
void waitFor (int ms)
{
    test::ManualGestureClock::current().pass (ms);
    test::deliverMessages();
}

constexpr int early = app::FirstFingerWait::waitMs - 1;     // a hand's second finger
constexpr int late = app::FirstFingerWait::waitMs + 60;     // one that took its time

// Fingers on an editor. The desktop a test runs on has no touch source to
// send from, so which finger an event is travels in its orientation.
struct Fingers
{
    Fingers (juce::Component& editor, app::TwoFingerScroll& scroll) : on (editor)
    {
        scroll.identify = [this] (const juce::MouseEvent& e)
        {
            return std::optional (app::TwoFingerScroll::Finger { juce::roundToInt (e.orientation), isFinger });
        };
    }

    void down (int finger, juce::Point<float> at)
    {
        pressed[finger] = at;
        on.mouseDown (event (finger, at, false));
    }

    void move (int finger, juce::Point<float> at)  { on.mouseDrag (event (finger, at, true)); }
    void up (int finger, juce::Point<float> at)    { on.mouseUp (event (finger, at, false)); }

    juce::MouseEvent event (int finger, juce::Point<float> at, bool dragged) const
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at, mods.withFlags (juce::ModifierKeys::leftButtonModifier),
                 0.0f, (float) finger, 0.0f, 0.0f, 0.0f, &on, &on, now, pressed[finger], now, 1, dragged };
    }

    juce::Component& on;
    juce::ModifierKeys mods;
    bool isFinger = true;   // false: a pencil, or a mouse
    juce::Point<float> pressed[3];
};

juce::MouseEvent rightClick (juce::Component& on, juce::Point<float> at)
{
    const auto now = juce::Time::getCurrentTime();
    return { juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::rightButtonModifier,
             0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &on, &on, now, at, now, 1, false };
}

struct Roll
{
    Roll()
    {
        roll.setPattern (pattern);
        roll.onPreviewNote = [this] (int, int) { ++heard; };
        viewport.setViewedComponent (&roll, false);
        viewport.setSize (600, 300);
        viewport.setViewPosition (0, 500);
    }

    ~Roll()  { viewport.setViewedComponent (nullptr, false); }

    juce::Point<float> at (double beat, int row) const
    {
        const auto left = (float) roll.getKeyboardWidth();
        return { left + 4.0f + (float) (beat * roll.getPixelsPerBeat()), 600.0f + (float) (row * 12) };
    }

    int heard = 0;
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    model::Generator synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
    model::Pattern pattern = synth.addPattern ("A", 16.0, nullptr);
    app::PianoRollComponent roll { undo };
    juce::Viewport viewport;
    Fingers fingers { roll, roll.getTwoFingerScroll() };
};
} // namespace

TEST_CASE ("The first finger of two draws no note, plays none and leaves nothing to undo", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;

    // Something to redo: a scroll does not cost it.
    r.undo.beginNewTransaction();
    r.pattern.addNote (8.0, 1.0, 40, 100, &r.undo);
    r.undo.undo();
    const auto before = r.pattern.state.createCopy();
    const auto view = r.viewport.getViewPosition();

    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.move (0, r.at (1.0, 0).translated (0.0f, -3.0f));
    waitFor (early);
    CHECK (r.pattern.getNumNotes() == 0);
    r.fingers.down (1, r.at (3.0, 0));
    waitFor (late);   // the wait does not come round after all
    r.fingers.move (0, r.at (1.0, 0).translated (0.0f, -40.0f));
    r.fingers.move (1, r.at (3.0, 0).translated (0.0f, -40.0f));
    CHECK (r.viewport.getViewPosition().y > view.y);
    r.fingers.up (0, r.at (1.0, 0));
    r.fingers.up (1, r.at (3.0, 0));
    waitFor (late);

    CHECK (r.pattern.state.isEquivalentTo (before));
    CHECK (r.heard == 0);
    CHECK (! r.undo.canUndo());
    CHECK (r.undo.redo());
    CHECK (r.pattern.getNumNotes() == 1);
}

TEST_CASE ("One finger still draws: at once on a tap, after the wait when moving", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.down (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 0);
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);   // no message loop in between
    CHECK (r.heard == 1);

    // Held and drawn along: what the finger did in the meantime is done.
    r.fingers.down (0, r.at (4.0, 0));
    r.fingers.move (0, r.at (5.0, 0));
    r.fingers.move (0, r.at (6.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);
    waitFor (late);
    REQUIRE (r.pattern.getNumNotes() == 2);
    CHECK (r.pattern.getNote (1).getStart() == 6.0);
    r.fingers.move (0, r.at (7.0, 0));
    CHECK (r.pattern.getNote (1).getStart() == 7.0);
    r.fingers.up (0, r.at (7.0, 0));

    // The whole of it one step, as ever.
    r.undo.undo();
    CHECK (r.pattern.getNumNotes() == 1);
}

TEST_CASE ("A finger held still draws once it lifts or moves off", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.move (0, r.at (1.0, 0).translated (3.0f, 0.0f));   // never quite still
    waitFor (late);
    CHECK (r.pattern.getNumNotes() == 0);   // it may be a long press yet
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);
    CHECK (r.heard == 1);

    r.fingers.down (0, r.at (4.0, 0));
    waitFor (late);
    r.fingers.move (0, r.at (6.0, 0));
    REQUIRE (r.pattern.getNumNotes() == 2);
    CHECK (r.pattern.getNote (1).getStart() == 6.0);
    r.fingers.up (0, r.at (6.0, 0));
    r.undo.undo();
    CHECK (r.pattern.getNumNotes() == 1);
}

TEST_CASE ("A pencil and a mouse are not waited for, but where they would draw", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.isFinger = false;
    r.fingers.down (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 0);   // held still, a long press too
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);

    // On the note there is: at once.
    r.fingers.down (0, r.at (1.0, 0));
    CHECK (r.heard == 2);
    r.fingers.up (0, r.at (1.0, 0));
}

TEST_CASE ("A long press where it would draw leaves nothing, and what there was to redo", "[two-finger]")
{
    test::ManualGestureClock clock;
    // As LongPressAsRightClick ends one.
    const auto longPress = [] (auto& editor, Fingers& fingers, juce::Point<float> at)
    {
        fingers.down (0, at);
        waitFor (late);
        editor.pressWasLong();
        fingers.up (0, at);
        editor.mouseDown (rightClick (editor, at));
        editor.mouseUp (rightClick (editor, at));
        waitFor (late);
    };

    SECTION ("the piano roll")
    {
        Roll r;
        r.undo.beginNewTransaction();
        r.pattern.addNote (8.0, 1.0, 40, 100, &r.undo);
        r.undo.undo();

        for (const bool finger : { true, false })
        {
            r.fingers.isFinger = finger;
            longPress (r.roll, r.fingers, r.at (1.0, 0));
            CHECK (r.pattern.getNumNotes() == 0);
            CHECK (r.heard == 0);
            CHECK (! r.undo.canUndo());
            CHECK (r.undo.canRedo());
        }

        // And the next tap draws.
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (r.pattern.getNumNotes() == 1);
    }

    SECTION ("the playlist")
    {
        juce::UndoManager undo;
        auto song = model::Song::create ("Test");
        auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
        auto pattern = synth.addPattern ("A", 4.0, nullptr);
        auto pictures = song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);
        app::PlaylistComponent playlist { undo };
        juce::Viewport viewport;
        playlist.setSong (song);
        playlist.setSelection (synth.getId(), pattern.getId());
        playlist.setTool (app::PlaylistComponent::Tool::paint);
        int flipbooks = 0;
        playlist.onNewFlipbook = [&flipbooks] (const juce::String&, double, double) { ++flipbooks; };
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (900, 400);
        playlist.hostViewportResized();
        Fingers fingers { playlist, playlist.getTwoFingerScroll() };

        undo.beginNewTransaction();
        song.getPlaylist().addClip (synth, pattern, 32.0, &undo);
        undo.undo();

        const auto x = (float) app::PlaylistComponent::labelWidth + 20.0f, y = (float) app::PlaylistComponent::fullHeaderHeight + 22.0f;
        longPress (playlist, fingers, { x, y });
        CHECK (song.getPlaylist().getClips().empty());
        CHECK (! undo.canUndo());
        CHECK (undo.canRedo());

        // Nor a flipbook on a row of pictures, whose window would come up.
        longPress (playlist, fingers, { x, y + (float) app::PlaylistComponent::wideRowHeight });
        CHECK (flipbooks == 0);
        fingers.down (0, { x, y + (float) app::PlaylistComponent::wideRowHeight });
        fingers.up (0, { x, y + (float) app::PlaylistComponent::wideRowHeight });
        waitFor (late);
        CHECK (flipbooks == 1);

        viewport.setViewedComponent (nullptr, false);
    }
}

TEST_CASE ("Whatever the first finger was on, a second takes it back", "[two-finger]")
{
    test::ManualGestureClock clock;
    for (const auto wait : { early, late })
    {
        // Each on a pattern with two notes, both selected.
        const auto check = [wait] (const char* what, app::PianoRollComponent::Tool tool, juce::ModifierKeys mods, double beat, double toBeat)
        {
            INFO (what << ", second finger after " << wait << " ms");
            Roll r;
            r.fingers.down (0, r.at (1.0, 0));
            r.fingers.up (0, r.at (1.0, 0));
            r.fingers.down (0, r.at (4.0, 0));
            r.fingers.up (0, r.at (4.0, 0));
            REQUIRE (r.pattern.getNumNotes() == 2);
            r.pattern.getNote (0).setLength (1.0, nullptr);
            r.pattern.getNote (1).setLength (1.0, nullptr);
            r.roll.selectAllNotes();
            r.roll.setTool (tool);
            r.fingers.mods = mods;
            const auto before = r.pattern.state.createCopy();
            const auto heard = r.heard;

            r.fingers.down (0, r.at (beat, 0));
            waitFor (wait);
            r.fingers.move (0, r.at (toBeat, 1));
            r.fingers.down (1, r.at (beat + 2.0, 2));
            r.fingers.move (0, r.at (toBeat + 1.0, 3));
            r.fingers.up (1, r.at (beat + 2.0, 2));
            r.fingers.up (0, r.at (toBeat + 1.0, 3));
            waitFor (late);

            CHECK (r.pattern.state.isEquivalentTo (before));
            CHECK (r.roll.getNumSelectedNotes() == 2);

            if (wait == early)
                CHECK (r.heard == heard);

            // The step to undo is the second note, as it was before.
            CHECK (r.undo.undo());
            CHECK (r.pattern.getNumNotes() == 1);
        };

        using Tool = app::PianoRollComponent::Tool;
        check ("drawing", Tool::draw, {}, 8.0, 9.0);
        check ("moving", Tool::draw, {}, 1.2, 2.2);
        check ("resizing", Tool::draw, {}, 1.88, 3.0);
        // The touch build's latched Alt, or a right button.
        check ("erasing", Tool::draw, app::isTouchUi ? juce::ModifierKeys::altModifier : juce::ModifierKeys::rightButtonModifier, 1.2, 4.2);
        check ("duplicating", Tool::draw, juce::ModifierKeys::commandModifier, 1.2, 6.2);
        check ("a rubber band", Tool::select, {}, 8.0, 0.5);
    }
}

TEST_CASE ("A finger lifted and put back goes on scrolling", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.down (1, r.at (3.0, 0));
    r.fingers.up (0, r.at (1.0, 0));
    r.fingers.down (0, r.at (1.0, 2));
    waitFor (late);
    const auto view = r.viewport.getViewPosition();
    r.fingers.move (0, r.at (1.0, 0));
    r.fingers.move (1, r.at (3.0, -2));
    CHECK (r.viewport.getViewPosition().y > view.y);
    CHECK (r.pattern.getNumNotes() == 0);
    r.fingers.up (0, r.at (1.0, 0));
    r.fingers.up (1, r.at (3.0, 0));

    // And with both up, one finger draws again.
    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);
}

TEST_CASE ("A finger whose first is elsewhere takes nothing back", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.up (0, r.at (1.0, 0));
    REQUIRE (r.pattern.getNumNotes() == 1);

    // The other hand rests on a toolbar: only the second finger comes here.
    r.fingers.down (1, r.at (4.0, 0));
    r.fingers.move (1, r.at (5.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);

    // One that comes meanwhile is on its own, whatever the stray one does.
    r.fingers.down (0, r.at (8.0, 0));
    r.fingers.up (1, r.at (5.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);
    r.fingers.up (0, r.at (8.0, 0));
    CHECK (r.pattern.getNumNotes() == 2);
}

TEST_CASE ("A press kept back is not played into another pattern", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    auto other = r.synth.addPattern ("B", 16.0, nullptr);
    r.fingers.down (0, r.at (1.0, 0));
    r.roll.setPattern (other);
    waitFor (late);
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 0);
    CHECK (other.getNumNotes() == 0);

    // The next is one again.
    r.fingers.down (0, r.at (1.0, 0));
    r.fingers.up (0, r.at (1.0, 0));
    CHECK (other.getNumNotes() == 1);
}

TEST_CASE ("The first finger of two changes nothing on the playlist", "[two-finger]")
{
    test::ManualGestureClock clock;
    constexpr float firstRow = (float) app::PlaylistComponent::fullHeaderHeight;
    constexpr float rowHeight = (float) app::PlaylistComponent::wideRowHeight;

    for (const auto wait : { early, late })
    {
        juce::UndoManager undo;
        auto song = model::Song::create ("Test");
        auto track = song.addGenerator ("Track", model::Generator::synthType, nullptr);
        song.getPlaylist().addClip (track, track.addPattern ("A", 4.0, nullptr), 0.0, nullptr);
        app::PlaylistComponent playlist { undo };
        playlist.setSong (song);
        playlist.setSelection (track.getId(), track.getPattern (0).getId());
        juce::Viewport viewport;
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (900, 400);
        playlist.hostViewportResized();
        Fingers fingers { playlist, playlist.getTwoFingerScroll() };

        const auto twoFingersFrom = [&] (juce::Point<float> at)
        {
            INFO ("from " << at.x << ", second finger after " << wait << " ms");
            const auto before = song.state.createCopy();
            fingers.down (0, at);
            waitFor (wait);
            fingers.move (0, at.translated (0.0f, 6.0f));
            fingers.down (1, at.translated (150.0f, 0.0f));
            fingers.up (0, at);
            fingers.up (1, at);
            waitFor (late);
            CHECK (song.state.isEquivalentTo (before));
            CHECK (! undo.canUndo());
        };

        twoFingersFrom ({ 600.0f, firstRow + rowHeight * 0.5f });   // empty grid: paints a clip
        twoFingersFrom ({ (float) app::PlaylistComponent::labelWidth + 15.0f, firstRow + rowHeight * 0.5f });   // the clip: moves it
        twoFingersFrom ({ 17.0f, firstRow + rowHeight - 11.0f });    // the row's mute
        twoFingersFrom (app::isTouchUi ? juce::Point<float> { (float) app::PlaylistComponent::labelWidth - 28.0f, firstRow + rowHeight * 0.5f }
                                       : juce::Point<float> { 82.0f, firstRow + rowHeight - 11.0f });    // its volume

        // And one finger on its own paints.
        fingers.down (0, { 600.0f, firstRow + rowHeight * 0.5f });
        fingers.up (0, { 600.0f, firstRow + rowHeight * 0.5f });
        CHECK (song.getPlaylist().getItems().size() == 2);
        viewport.setViewedComponent (nullptr, false);
    }
}

TEST_CASE ("Two fingers tapped undo, three redo, and nothing else does", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.roll.onUndo = [&r] { r.undo.undo(); };
    r.roll.onRedo = [&r] { r.undo.redo(); };

    for (const double beat : { 8.0, 10.0 })
    {
        r.fingers.down (0, r.at (beat, 5));
        r.fingers.up (0, r.at (beat, 5));
    }

    REQUIRE (r.pattern.getNumNotes() == 2);
    const auto view = r.viewport.getViewPosition();
    const auto tap = [&r] (int count, int heldFor, float wander)
    {
        for (int i = 0; i < count; ++i)
            r.fingers.down (i, r.at (1.0 + i, 0));

        waitFor (heldFor);

        for (int i = 0; i < count; ++i)
            r.fingers.move (i, r.at (1.0 + i, 0).translated (0.0f, -wander));

        for (int i = 0; i < count; ++i)
            r.fingers.up (i, r.at (1.0 + i, 0).translated (0.0f, -wander));

        waitFor (late);
    };

    SECTION ("a tap, and the view stays")
    {
        tap (2, 60, 4.0f);
        CHECK (r.pattern.getNumNotes() == 1);
        CHECK (r.viewport.getViewPosition() == view);
        tap (2, 60, 0.0f);
        CHECK (r.pattern.getNumNotes() == 0);
        tap (3, 60, 4.0f);
        CHECK (r.pattern.getNumNotes() == 1);
        CHECK (r.viewport.getViewPosition() == view);
        tap (3, 60, 0.0f);
        CHECK (r.pattern.getNumNotes() == 2);
    }

    SECTION ("the first finger had begun something: that goes, and one edit")
    {
        r.fingers.down (0, r.at (8.2, 5));   // on a note, which it takes hold of
        waitFor (late);
        r.fingers.down (1, r.at (12.0, 5));
        r.fingers.up (0, r.at (8.2, 5));
        r.fingers.up (1, r.at (12.0, 5));
        CHECK (r.pattern.getNumNotes() == 1);
    }

    SECTION ("a scroll, a hold and a finger put back are none")
    {
        tap (2, 60, 30.0f);
        tap (2, 400, 0.0f);
        tap (3, 60, 30.0f);

        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.down (1, r.at (2.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        r.fingers.up (1, r.at (2.0, 0));
        CHECK (r.pattern.getNumNotes() == 2);
        CHECK (! r.undo.canRedo());
    }

    SECTION ("nor a tap with another pattern come in between")
    {
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.down (1, r.at (2.0, 0));
        r.roll.setPattern (r.synth.addPattern ("B", 16.0, nullptr));
        r.fingers.up (0, r.at (1.0, 0));
        r.fingers.up (1, r.at (2.0, 0));
        CHECK (r.pattern.getNumNotes() == 2);
    }

    SECTION ("a third finger left behind is no part of the next press")
    {
        for (int i = 0; i < 3; ++i)
            r.fingers.down (i, r.at (1.0 + i, 0));

        r.fingers.up (0, r.at (1.0, 0));
        r.fingers.up (1, r.at (2.0, 0));
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.up (2, r.at (3.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (r.pattern.getNumNotes() == 3);   // one finger, drawing
    }
}

// On JUCE's own timer: the one test here that is.
TEST_CASE ("The wait is as long as it says, after a quiet spell too", "[two-finger]")
{
    Roll r;
    app::FirstFingerWait wait;
    double played = 0.0;
    wait.play = [&played] (app::FirstFingerWait::Step, const juce::MouseEvent&) { played = juce::Time::getMillisecondCounterHiRes(); };

    for (const int asleep : { 0, 30, 60, 90 })
    {
        juce::Thread::sleep (asleep);
        played = 0.0;
        const auto held = juce::Time::getMillisecondCounterHiRes();
        wait.hold (r.fingers.event (0, {}, false));

        for (int i = 0; i < 4000 && wait.isHolding(); ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);

        CHECK (played - held > app::FirstFingerWait::waitMs - 2.0);
    }
}
