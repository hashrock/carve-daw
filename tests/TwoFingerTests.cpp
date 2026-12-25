// Two fingers on the piano roll and the playlist: they scroll and zoom, and
// the one that lands first leaves nothing behind -- no note, no sound, nothing
// to undo or redo. And one finger, which moves the view and edits only what is
// selected (src/app/FingerEdit.h). Played in as the touches arrive, one event at a time.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

#include "ManualGestureClock.h"
#include "MessagePump.h"
#include "WindowlessPeer.h"
#include "app/PencilTaps.h"
#include "app/PianoRollComponent.h"
#include "app/PlaylistComponent.h"
#include "app/TouchSettings.h"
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
constexpr int longEnough = app::HoldRing::holdMs + 60;      // for a long press

// Fingers on an editor. The desktop a test runs on has no touch source to
// send from, so which finger an event is travels in its orientation.
struct Fingers
{
    Fingers (juce::Component& editor, app::TwoFingerScroll& scroll) : on (editor)
    {
        scroll.identify = [this] (const juce::MouseEvent& e)
        {
            return std::optional (app::TwoFingerScroll::Finger { juce::roundToInt (e.orientation), kind });
        };
    }

    // By as much on the glass, wherever the view has got to under it.
    void slide (int finger, juce::Point<float> by)
    {
        onGlass[finger] += by;
        on.mouseDrag (event (finger, on.getLocalPoint (nullptr, onGlass[finger]), true));
    }

    void liftHere (int finger)  { on.mouseUp (event (finger, on.getLocalPoint (nullptr, onGlass[finger]), false)); }

    void tap (juce::Point<float> at)
    {
        down (0, at);
        up (0, at);
    }

    void down (int finger, juce::Point<float> at)
    {
        onGlass[finger] = on.localPointToGlobal (at);
        pressed[finger] = at;
        on.mouseDown (event (finger, at, false));
    }

    void move (int finger, juce::Point<float> at)
    {
        onGlass[finger] = on.localPointToGlobal (at);
        on.mouseDrag (event (finger, at, true));
    }

    void up (int finger, juce::Point<float> at)    { on.mouseUp (event (finger, at, false)); }

    juce::MouseEvent event (int finger, juce::Point<float> at, bool dragged) const
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at, mods.withFlags (juce::ModifierKeys::leftButtonModifier),
                 0.0f, (float) finger, 0.0f, 0.0f, 0.0f, &on, &on, now, pressed[finger], now, 1, dragged };
    }

    juce::Component& on;
    juce::ModifierKeys mods;
    app::TwoFingerScroll::Kind kind = app::TwoFingerScroll::Kind::finger;
    juce::Point<float> pressed[3], onGlass[3];
};

// Settings > Editing, put back after the test: there is one set of them.
struct With
{
    explicit With (app::touchsettings::Settings settings)  { app::touchsettings::set (settings); }
    ~With()                                                { app::touchsettings::set ({}); }
};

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

TEST_CASE ("A tap draws, a drag moves the view, and what is selected moves", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.down (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 0);
    r.fingers.up (0, r.at (1.0, 0));
    REQUIRE (r.pattern.getNumNotes() == 1);   // no message loop in between
    CHECK (r.heard == 1);

    SECTION ("from empty grid, at once, and with nothing to undo")
    {
        const auto view = r.viewport.getViewPosition();
        r.fingers.down (0, r.at (6.0, 0));
        r.fingers.slide (0, { 0.0f, -12.0f });
        CHECK (r.viewport.getViewPosition() == view);   // no jump by what it took to tell
        r.fingers.slide (0, { 0.0f, -30.0f });
        CHECK (r.viewport.getViewPosition().y == view.y + 30);
        waitFor (late);
        r.fingers.slide (0, { 0.0f, 10.0f });
        CHECK (r.viewport.getViewPosition().y == view.y + 20);
        waitFor (200);
        r.fingers.liftHere (0);
        waitFor (late);
        CHECK (r.viewport.getViewPosition().y == view.y + 20);   // it had stopped
        CHECK (r.pattern.getNumNotes() == 1);
        r.undo.undo();
        CHECK (r.pattern.getNumNotes() == 0);
    }

    SECTION ("from a note that is not selected")
    {
        r.roll.deselectAll();
        const auto before = r.pattern.state.createCopy();
        const auto view = r.viewport.getViewPosition();
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.slide (0, { 0.0f, -12.0f });
        r.fingers.slide (0, { 0.0f, -30.0f });
        r.fingers.liftHere (0);
        CHECK (r.viewport.getViewPosition().y == view.y + 30);
        CHECK (r.pattern.state.isEquivalentTo (before));
        CHECK (r.roll.getNumSelectedNotes() == 0);
        CHECK (r.heard == 1);
    }

    SECTION ("from the selected one, once it is clear there is no second finger")
    {
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.move (0, r.at (2.0, 0));
        r.fingers.move (0, r.at (3.0, 0));
        CHECK (r.pattern.getNote (0).getStart() == 1.0);
        waitFor (late);
        CHECK (r.pattern.getNote (0).getStart() == 3.0);
        r.fingers.move (0, r.at (4.0, 0));
        CHECK (r.pattern.getNote (0).getStart() == 4.0);
        r.fingers.up (0, r.at (4.0, 0));

        // The whole of it one step, as ever; and one over before the wait is
        // too.
        r.undo.undo();
        CHECK (r.pattern.getNote (0).getStart() == 1.0);
        r.fingers.down (0, r.at (1.0, 0));
        r.fingers.move (0, r.at (3.0, 0));
        r.fingers.up (0, r.at (3.0, 0));
        CHECK (r.pattern.getNote (0).getStart() == 3.0);
    }
}

TEST_CASE ("The view glides on from a flick, until it is touched", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    const auto flick = [&r]
    {
        r.fingers.down (0, r.at (6.0, 0));

        for (int i = 0; i < 4; ++i)
        {
            waitFor (10);
            r.fingers.slide (0, { 0.0f, -15.0f });
        }

        r.fingers.liftHere (0);
    };

    flick();
    const auto atLift = r.viewport.getViewPosition().y;
    waitFor (100);
    const auto gliding = r.viewport.getViewPosition().y;
    CHECK (gliding > atLift);

    SECTION ("it comes to rest")
    {
        waitFor (4000);
        const auto atRest = r.viewport.getViewPosition().y;
        CHECK (atRest > gliding);
        waitFor (1000);
        CHECK (r.viewport.getViewPosition().y == atRest);
    }

    SECTION ("a finger on it stops it, and does nothing else")
    {
        r.fingers.down (0, r.at (6.0, 0));
        waitFor (100);
        r.fingers.up (0, r.at (6.0, 0));
        waitFor (500);
        CHECK (r.viewport.getViewPosition().y == gliding);
    }

    SECTION ("another pattern stops it")
    {
        r.roll.setPattern (r.synth.addPattern ("B", 16.0, nullptr));
        const auto there = r.viewport.getViewPosition();
        waitFor (500);
        CHECK (r.viewport.getViewPosition() == there);
    }

    CHECK (r.pattern.getNumNotes() == 0);
    CHECK (! r.undo.canUndo());
}

TEST_CASE ("Whatever is selected, every tap on empty grid draws", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;

    for (const double beat : { 1.0, 4.0, 8.0 })
        r.fingers.tap (r.at (beat, 0));

    CHECK (r.pattern.getNumNotes() == 3);
    r.roll.selectAllNotes();
    r.fingers.tap (r.at (6.0, 0));
    CHECK (r.pattern.getNumNotes() == 4);
    CHECK (r.roll.getNumSelectedNotes() == 1);
    r.fingers.tap (r.at (1.0, 0));   // which selects it
    r.fingers.tap (r.at (2.5, 0));
    CHECK (r.pattern.getNumNotes() == 5);
}

TEST_CASE ("A finger held a while still taps", "[two-finger]")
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
}

TEST_CASE ("The select tool picks a range, from on a note too", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;

    for (const double beat : { 1.0, 3.0, 8.0 })
        r.fingers.tap (r.at (beat, 0));

    r.roll.setTool (app::PianoRollComponent::Tool::select);
    r.fingers.tap (r.at (5.0, 1));   // which lets go, and draws nothing
    CHECK (r.roll.getNumSelectedNotes() == 0);
    const auto before = r.pattern.state.createCopy();
    const auto view = r.viewport.getViewPosition();

    for (const double from : { 0.5, 1.0 })   // beside the first, and on it
    {
        r.roll.deselectAll();
        r.fingers.down (0, r.at (from, 0));
        waitFor (late);
        r.fingers.move (0, r.at (5.0, 1));
        r.fingers.up (0, r.at (5.0, 1));
        CHECK (r.roll.getNumSelectedNotes() == 2);
        CHECK (r.pattern.state.isEquivalentTo (before));
        CHECK (r.viewport.getViewPosition() == view);
    }

    // Straight along the row.
    r.fingers.down (0, r.at (0.5, 0));
    waitFor (late);
    r.fingers.move (0, r.at (5.0, 0));
    r.fingers.up (0, r.at (5.0, 0));
    CHECK (r.roll.getNumSelectedNotes() == 2);

    // Two taps are a double click on empty grid here, which adds one.
    r.fingers.tap (r.at (12.0, 0));
    CHECK (! r.roll.getTwoFingerScroll().isDoubleTap());
    r.fingers.tap (r.at (12.0, 0));
    CHECK (r.roll.getTwoFingerScroll().isDoubleTap());
    r.fingers.down (0, r.at (0.5, 0));
    waitFor (late);
    r.fingers.move (0, r.at (5.0, 0));
    r.fingers.up (0, r.at (5.0, 0));

    // What it picked moves, and held goes.
    r.fingers.down (0, r.at (1.0, 0));
    waitFor (late);
    r.fingers.move (0, r.at (2.0, 0));
    r.fingers.up (0, r.at (2.0, 0));
    CHECK (r.pattern.getNote (0).getStart() == 2.0);
    CHECK (r.pattern.getNote (1).getStart() == 4.0);
    r.fingers.down (0, r.at (2.0, 0));
    waitFor (longEnough);
    r.fingers.up (0, r.at (2.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);
}

TEST_CASE ("A pencil draws along a drag, and a mouse is a mouse", "[two-finger]")
{
    test::ManualGestureClock clock;
    using Kind = app::TwoFingerScroll::Kind;
    Roll r;
    r.fingers.kind = Kind::pencil;
    const auto view = r.viewport.getViewPosition();
    r.fingers.down (0, r.at (4.0, 0));
    r.fingers.move (0, r.at (5.0, 0));
    CHECK (r.pattern.getNumNotes() > 0);   // nothing to wait for
    r.fingers.move (0, r.at (7.0, 0));
    r.fingers.up (0, r.at (7.0, 0));
    CHECK (r.viewport.getViewPosition() == view);

    // Every cell from where it came down, in one step.
    const auto notes = r.pattern.getNotes();
    CHECK (notes.size() >= 4);
    CHECK (r.roll.getNumSelectedNotes() == (int) notes.size());

    for (const auto& note : notes)
    {
        CHECK (note.getStart() >= 4.0);
        CHECK (note.getStart() <= 7.0);
    }

    // On what is selected it moves.
    r.fingers.down (0, r.at (4.0, 0));
    r.fingers.move (0, r.at (5.0, 0));
    r.fingers.up (0, r.at (5.0, 0));
    CHECK (r.pattern.getNumNotes() == (int) notes.size());
    r.undo.undo();
    r.undo.undo();
    CHECK (r.pattern.getNumNotes() == 0);

    // At once where it lands, as on the desktop.
    r.fingers.kind = Kind::mouse;
    r.fingers.down (0, r.at (1.0, 0));
    CHECK (r.pattern.getNumNotes() == 1);

    // A hand on the glass meanwhile is nothing.
    r.fingers.kind = Kind::finger;
    r.fingers.down (0, r.at (8.0, 0));
    r.fingers.up (0, r.at (8.0, 0));
    r.fingers.kind = Kind::mouse;
    r.fingers.move (0, r.at (2.0, 0));
    r.fingers.up (0, r.at (2.0, 0));
    REQUIRE (r.pattern.getNumNotes() == 1);
    CHECK (r.pattern.getNote (0).getStart() == 2.0);
}

TEST_CASE ("A long press deletes what it is on, and on empty grid opens a menu", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    std::function<void (int)> answer;
    juce::StringArray items;
    r.roll.showFingerMenu = [&] (const juce::PopupMenu& menu, const juce::PopupMenu::Options&, std::function<void (int)> chosen)
    {
        items.clear();

        for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
            if (! it.getItem().isSeparator)
                items.add (it.getItem().text);

        answer = std::move (chosen);
    };

    // Something to redo, which it does not cost.
    r.fingers.tap (r.at (1.0, 0));
    r.fingers.tap (r.at (8.0, 0));
    r.undo.undo();
    r.roll.deselectAll();
    const auto before = r.pattern.state.createCopy();

    const auto hold = [&r] (juce::Point<float> at)
    {
        r.fingers.down (0, at);
        waitFor (longEnough);
    };

    SECTION ("on empty grid")
    {
        hold (r.at (4.0, 0));
        CHECK (items.isEmpty());   // when it lifts
        r.fingers.up (0, r.at (4.0, 0));
        CHECK (items.contains (TRANS ("Paste")));
        CHECK (r.pattern.state.isEquivalentTo (before));
        CHECK (r.undo.canRedo());
        answer (0);

        // And the next tap draws.
        r.fingers.tap (r.at (4.0, 0));
        CHECK (r.pattern.getNumNotes() == 2);
    }

    SECTION ("on a note, which goes at once")
    {
        const auto heard = r.heard;
        hold (r.at (1.0, 0));
        CHECK (r.pattern.getNumNotes() == 0);   // before it lifts

        // It has done what it does, wherever it goes now.
        r.fingers.move (0, r.at (3.0, 1));
        r.fingers.up (0, r.at (3.0, 1));
        CHECK (r.pattern.getNumNotes() == 0);
        CHECK (items.isEmpty());
        CHECK (r.heard == heard);
        r.undo.undo();
        CHECK (r.pattern.state.isEquivalentTo (before));

        // And the next tap draws.
        r.fingers.tap (r.at (4.0, 0));
        CHECK (r.pattern.getNumNotes() == 2);
    }

    SECTION ("on one of several selected, they all go, in one step")
    {
        r.fingers.tap (r.at (4.0, 0));
        r.roll.selectAllNotes();
        hold (r.at (1.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (r.pattern.getNumNotes() == 0);
        r.undo.undo();
        CHECK (r.pattern.getNumNotes() == 2);
    }

    SECTION ("beside a selected one, near enough to drag it, it stays")
    {
        r.pattern.getNote (0).setLength (0.2, nullptr);
        r.fingers.tap (r.at (1.0, 0));
        REQUIRE (r.roll.getNumSelectedNotes() == 1);
        const auto beside = r.at (1.0, 0).translated (4.0f, 12.0f);
        hold (beside);
        r.fingers.up (0, beside);
        CHECK (r.pattern.getNumNotes() == 1);
    }

    SECTION ("dragged on, empty grid is a range")
    {
        hold (r.at (4.0, -1));
        r.fingers.move (0, r.at (0.5, 1));
        r.fingers.up (0, r.at (0.5, 1));
        CHECK (r.roll.getNumSelectedNotes() == 1);
        CHECK (items.isEmpty());
        CHECK (r.pattern.state.isEquivalentTo (before));
    }

    SECTION ("a second finger after it scrolls, and what went is one step")
    {
        hold (r.at (1.0, 0));
        r.fingers.down (1, r.at (4.0, 0));
        r.fingers.up (1, r.at (4.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (items.isEmpty());
        CHECK (r.pattern.getNumNotes() == 0);
        r.undo.undo();
        CHECK (r.pattern.state.isEquivalentTo (before));
    }
}

namespace
{
// The playlist with one row of clips, each a bar of the same pattern.
struct Grid
{
    explicit Grid (std::vector<double> starts)
    {
        for (const auto start : starts)
            song.getPlaylist().addClip (track, pattern, start, nullptr);

        playlist.setSong (song);
        playlist.setSelection (track.getId(), pattern.getId());
        playlist.showFingerMenu = [this] (const juce::PopupMenu&, const juce::PopupMenu::Options&, std::function<void (int)>) { ++menus; };
        playlist.onFingerNews = [this] (const juce::String&) { ++news; };
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (900, 400);
        playlist.hostViewportResized();
    }

    ~Grid()  { viewport.setViewedComponent (nullptr, false); }

    juce::Point<float> at (double beat, int row = 0) const
    {
        return { (float) app::PlaylistComponent::labelWidth + (float) beat * barPixels / 4.0f,
                 (float) app::PlaylistComponent::fullHeaderHeight + ((float) row + 0.5f) * (float) app::PlaylistComponent::wideRowHeight };
    }

    std::vector<double> starts() const
    {
        std::vector<double> all;

        for (const auto& clip : song.getPlaylist().getClips())
            all.push_back (clip.getStart());

        std::sort (all.begin(), all.end());
        return all;
    }

    // How long the clip that starts there plays.
    double lengthAt (double start) const
    {
        for (const auto& clip : song.getPlaylist().getClips())
            if (std::abs (clip.getStart() - start) < 1.0e-6)
                return clip.getLength (pattern.getLengthBeats());

        return 0.0;
    }

    static constexpr float barPixels = 56.0f;   // at the zoom it opens at
    int menus = 0, news = 0;
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    model::Generator track = song.addGenerator ("Track", model::Generator::synthType, nullptr);
    model::Pattern pattern = track.addPattern ("A", 4.0, nullptr);
    app::PlaylistComponent playlist { undo };
    juce::Viewport viewport;
    Fingers fingers { playlist, playlist.getTwoFingerScroll() };
};
} // namespace

TEST_CASE ("One finger on the playlist's rows", "[two-finger]")
{
    test::ManualGestureClock clock;
    Grid g ({ 8.0 });
    using Starts = std::vector<double>;

    SECTION ("a tap lays a clip, a drag none")
    {
        g.fingers.tap (g.at (18.0));
        CHECK (g.starts() == Starts { 8.0, 16.0 });
        g.fingers.tap (g.at (22.0));   // the last is only just down
        CHECK (g.starts() == Starts { 8.0, 16.0, 20.0 });

        g.song.getPlaylist().addClip (g.track, g.pattern, 400.0, nullptr);   // somewhere to go
        const auto before = g.song.state.createCopy();
        g.fingers.down (0, g.at (30.0));
        g.fingers.slide (0, { -20.0f, 0.0f });
        g.fingers.slide (0, { -40.0f, 0.0f });
        g.fingers.liftHere (0);
        CHECK (g.viewport.getViewPositionX() == 40);
        CHECK (g.song.state.isEquivalentTo (before));
    }

    SECTION ("a clip not selected stays where it is, a selected one comes along")
    {
        g.fingers.down (0, g.at (9.0));
        waitFor (late);
        g.fingers.slide (0, { 20.0f, 0.0f });
        g.fingers.slide (0, { 60.0f, 0.0f });
        waitFor (200);   // no flick
        g.fingers.liftHere (0);
        CHECK (g.starts() == Starts { 8.0 });
        CHECK (! g.undo.canUndo());
        g.viewport.setViewPosition (0, 0);

        g.fingers.tap (g.at (9.0));
        g.fingers.down (0, g.at (9.0));
        waitFor (late);
        g.fingers.move (0, g.at (13.0));
        g.fingers.up (0, g.at (13.0));
        CHECK (g.starts() == Starts { 12.0 });
    }

    SECTION ("held it goes, at once")
    {
        g.fingers.down (0, g.at (9.0));
        waitFor (longEnough);
        CHECK (g.starts().empty());
        g.fingers.move (0, g.at (13.0));
        g.fingers.up (0, g.at (13.0));
        CHECK (g.starts().empty());
        CHECK (g.menus == 0);
        g.undo.undo();
        CHECK (g.starts() == Starts { 8.0 });
    }

    SECTION ("with something selected every tap beside it lays a clip")
    {
        g.fingers.tap (g.at (9.0));
        g.fingers.tap (g.at (18.0));
        CHECK (g.starts() == Starts { 8.0, 16.0 });
        g.playlist.keyPressed (juce::KeyPress ('a', juce::ModifierKeys::commandModifier, 0));
        g.fingers.tap (g.at (13.0));   // the bar next to one
        g.fingers.tap (g.at (22.0));
        CHECK (g.starts() == Starts { 8.0, 12.0, 16.0, 20.0 });
    }

    SECTION ("a pencil lays them along the drag, the select tool picks them")
    {
        g.fingers.kind = app::TwoFingerScroll::Kind::pencil;
        g.fingers.down (0, g.at (18.0));
        g.fingers.move (0, g.at (22.0));
        g.fingers.move (0, g.at (26.0));
        g.fingers.up (0, g.at (26.0));
        CHECK (g.starts() == Starts { 8.0, 16.0, 20.0, 24.0 });

        g.fingers.kind = app::TwoFingerScroll::Kind::finger;
        g.playlist.setTool (app::PlaylistComponent::Tool::select);
        g.fingers.tap (g.at (13.0));   // which lets go, and lays nothing
        g.fingers.down (0, g.at (9.0));
        waitFor (late);
        g.fingers.move (0, g.at (22.0));
        g.fingers.up (0, g.at (22.0));
        g.fingers.down (0, g.at (9.0));
        waitFor (longEnough);
        g.fingers.up (0, g.at (9.0));
        CHECK (g.starts() == Starts { 24.0 });   // the three it picked, in one step
        g.undo.undo();
        CHECK (g.starts() == Starts { 8.0, 16.0, 20.0, 24.0 });
    }
}

TEST_CASE ("Set to draw, a finger's drag with the pen draws, once it is clear there is no second", "[two-finger]")
{
    test::ManualGestureClock clock;
    With settings ({ app::touchsettings::PenDrag::draw });

    SECTION ("on the piano roll")
    {
        Roll r;
        const auto view = r.viewport.getViewPosition();
        r.fingers.down (0, r.at (4.0, 0));
        r.fingers.move (0, r.at (5.0, 0));
        CHECK (r.pattern.getNumNotes() == 0);
        waitFor (late);
        CHECK (r.pattern.getNumNotes() > 0);
        r.fingers.move (0, r.at (7.0, 0));
        CHECK (r.pattern.getNumNotes() >= 4);

        // A late second finger takes it all back.
        r.fingers.down (1, r.at (9.0, 0));
        CHECK (r.pattern.getNumNotes() == 0);
        r.fingers.move (1, r.at (9.0, 4));
        r.fingers.up (1, r.at (9.0, 4));
        r.fingers.up (0, r.at (7.0, 0));
        CHECK (! r.undo.canUndo());
        r.viewport.setViewPosition (view);

        // Over before the wait: all at once, in one step.
        r.fingers.down (0, r.at (4.0, 0));
        r.fingers.move (0, r.at (7.0, 0));
        r.fingers.up (0, r.at (7.0, 0));
        CHECK (r.pattern.getNumNotes() >= 4);
        r.undo.undo();
        CHECK (r.pattern.getNumNotes() == 0);

        // And the select tool still selects.
        r.fingers.tap (r.at (4.0, 0));
        r.roll.setTool (app::PianoRollComponent::Tool::select);
        r.roll.deselectAll();
        r.fingers.down (0, r.at (3.0, 0));
        waitFor (late);
        r.fingers.move (0, r.at (6.0, 0));
        r.fingers.up (0, r.at (6.0, 0));
        CHECK (r.pattern.getNumNotes() == 1);
        CHECK (r.roll.getNumSelectedNotes() == 1);
    }

    SECTION ("on the playlist, over what is there")
    {
        Grid g ({ 8.0 });
        g.fingers.down (0, g.at (9.0));   // on a clip that is not selected, which stays
        waitFor (late);
        g.fingers.move (0, g.at (13.0));
        g.fingers.move (0, g.at (17.0));
        g.fingers.up (0, g.at (17.0));
        CHECK (g.starts() == std::vector<double> { 8.0, 12.0, 16.0 });
        g.undo.undo();
        CHECK (g.starts() == std::vector<double> { 8.0 });
    }
}

TEST_CASE ("Set to pick a range, a finger's drag with the pen does, and a tap still draws", "[two-finger]")
{
    test::ManualGestureClock clock;
    With settings ({ app::touchsettings::PenDrag::range });
    Roll r;
    r.fingers.tap (r.at (1.0, 0));
    r.fingers.tap (r.at (3.0, 0));
    CHECK (r.pattern.getNumNotes() == 2);
    r.roll.deselectAll();
    const auto view = r.viewport.getViewPosition();
    r.fingers.down (0, r.at (1.0, 0));
    waitFor (late);
    r.fingers.move (0, r.at (5.0, 0));
    r.fingers.up (0, r.at (5.0, 0));
    CHECK (r.roll.getNumSelectedNotes() == 2);
    CHECK (r.viewport.getViewPosition() == view);
    r.fingers.tap (r.at (8.0, 0));
    CHECK (r.pattern.getNumNotes() == 3);

    Grid g ({ 8.0, 12.0 });
    g.fingers.down (0, g.at (9.0));
    waitFor (late);
    g.fingers.move (0, g.at (13.0));
    g.fingers.up (0, g.at (13.0));
    g.playlist.keyPressed (juce::KeyPress (juce::KeyPress::backspaceKey));
    CHECK (g.starts().empty());
}

TEST_CASE ("Set to ask, a long press has a menu of what it is on", "[two-finger]")
{
    test::ManualGestureClock clock;
    With settings ({ app::touchsettings::PenDrag::view, app::touchsettings::Hold::menu });
    std::function<void (int)> answer;
    std::map<juce::String, int> items;

    const auto show = [&] (const juce::PopupMenu& menu, const juce::PopupMenu::Options&, std::function<void (int)> chosen)
    {
        items.clear();

        for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
            if (! it.getItem().isSeparator)
                items[it.getItem().text] = it.getItem().itemID;

        answer = std::move (chosen);
    };

    const auto deletes = [&] { answer (items.at (TRANS ("Delete"))); };

    SECTION ("on the piano roll")
    {
        Roll r;
        r.roll.showFingerMenu = show;
        r.fingers.tap (r.at (1.0, 0));
        r.fingers.tap (r.at (3.0, 0));
        r.roll.deselectAll();
        const auto before = r.pattern.state.createCopy();

        r.fingers.down (0, r.at (1.0, 0));
        waitFor (longEnough);
        CHECK (items.empty());   // when it lifts
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (r.roll.getNumSelectedNotes() == 1);
        CHECK (r.pattern.state.isEquivalentTo (before));
        answer (items.at (TRANS ("Duplicate")));
        CHECK (r.pattern.getNumNotes() == 3);
        r.undo.undo();

        // One of several selected: for all of them.
        r.roll.selectAllNotes();
        r.fingers.down (0, r.at (1.0, 0));
        waitFor (longEnough);
        r.fingers.up (0, r.at (1.0, 0));
        deletes();
        CHECK (r.pattern.getNumNotes() == 0);
        r.undo.undo();
        CHECK (r.pattern.state.isEquivalentTo (before));

        // Dragged on it is a range, and a second finger makes nothing of it.
        r.roll.deselectAll();
        items.clear();
        r.fingers.down (0, r.at (1.0, 0));
        waitFor (longEnough);
        r.fingers.move (0, r.at (5.0, 0));
        r.fingers.up (0, r.at (5.0, 0));
        CHECK (r.roll.getNumSelectedNotes() == 2);
        r.roll.deselectAll();
        r.fingers.down (0, r.at (1.0, 0));
        waitFor (longEnough);
        r.fingers.down (1, r.at (4.0, 0));
        r.fingers.up (1, r.at (4.0, 0));
        r.fingers.up (0, r.at (1.0, 0));
        CHECK (r.roll.getNumSelectedNotes() == 0);
        CHECK (items.empty());
        CHECK (r.pattern.state.isEquivalentTo (before));

        // Empty grid's is as ever.
        r.fingers.down (0, r.at (8.0, 0));
        waitFor (longEnough);
        r.fingers.up (0, r.at (8.0, 0));
        CHECK (items.contains (TRANS ("Paste")));
    }

    SECTION ("on the playlist")
    {
        Grid g ({ 8.0, 16.0 });
        g.playlist.showFingerMenu = show;
        g.fingers.down (0, g.at (9.0));
        waitFor (longEnough);
        g.fingers.up (0, g.at (9.0));
        CHECK (g.starts() == std::vector<double> { 8.0, 16.0 });
        juce::String opened;
        g.playlist.onEditPattern = [&opened] (const juce::String&, const juce::String& id) { opened = id; };
        answer (items.at (TRANS ("Open in Piano Roll")));
        CHECK (opened == g.pattern.getId());
        deletes();
        CHECK (g.starts() == std::vector<double> { 16.0 });
        deletes();   // nothing is selected now
        CHECK (g.starts() == std::vector<double> { 16.0 });
    }
}

TEST_CASE ("A pencil set to draw does with the select tool too, and one set to a finger's moves the view", "[two-finger]")
{
    test::ManualGestureClock clock;
    using app::touchsettings::PencilDrag;
    const auto drag = [] (Fingers& fingers, juce::Point<float> from, juce::Point<float> to)
    {
        fingers.kind = app::TwoFingerScroll::Kind::pencil;
        fingers.down (0, from);
        fingers.move (0, to);
        fingers.up (0, to);
    };

    SECTION ("draws")
    {
        With settings ({ {}, {}, PencilDrag::draw });
        Roll r;
        r.roll.setTool (app::PianoRollComponent::Tool::select);
        drag (r.fingers, r.at (4.0, 0), r.at (7.0, 0));
        CHECK (r.pattern.getNumNotes() >= 4);

        Grid g ({});
        g.playlist.setTool (app::PlaylistComponent::Tool::select);
        drag (g.fingers, g.at (1.0), g.at (5.0));
        CHECK (g.starts() == std::vector<double> { 0.0, 4.0 });
    }

    SECTION ("a finger's")
    {
        With settings ({ {}, {}, PencilDrag::finger });
        Roll r;
        const auto view = r.viewport.getViewPosition();
        r.fingers.kind = app::TwoFingerScroll::Kind::pencil;
        r.fingers.down (0, r.at (6.0, 0));
        r.fingers.slide (0, { 0.0f, -12.0f });
        r.fingers.slide (0, { 0.0f, -30.0f });
        waitFor (200);
        r.fingers.liftHere (0);
        CHECK (r.viewport.getViewPosition().y == view.y + 30);
        CHECK (r.pattern.getNumNotes() == 0);
    }
}

TEST_CASE ("What is selected is grabbed from further off than it is drawn, but tapped where it is", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    const auto drag = [&r] (juce::Point<float> from, juce::Point<float> by)
    {
        r.fingers.down (0, from);
        waitFor (late);
        r.fingers.move (0, from + by);
        r.fingers.up (0, from + by);
    };
    const auto beat = (float) r.roll.getPixelsPerBeat();

    r.fingers.tap (r.at (4.0, 0));
    r.pattern.getNote (0).setLength (0.2, nullptr);
    r.roll.deselectAll();
    const auto left = r.at (4.0, 0).x - 4.0f, right = left + beat * 0.2f, y = r.at (4.0, 0).y;

    // Thin, and not selected: just beside it is on it, further off is not.
    r.fingers.tap ({ left - 4.0f, y });
    CHECK (r.pattern.getNumNotes() == 1);
    REQUIRE (r.roll.getNumSelectedNotes() == 1);

    SECTION ("the note itself all over, and a little round it")
    {
        drag ({ right - 1.0f, y }, { beat, 0.0f });
        CHECK (r.pattern.getNote (0).getStart() == 5.0);
        CHECK (r.pattern.getNote (0).getLength() == 0.2);
        drag ({ left + beat - 6.0f, y + 12.0f }, { beat, 0.0f });
        CHECK (r.pattern.getNote (0).getStart() == 6.0);
    }

    SECTION ("a tap beside it puts down the next")
    {
        r.fingers.tap ({ right + 8.0f, y });
        CHECK (r.pattern.getNumNotes() == 2);
        r.fingers.tap (r.at (8.0, 0));
        CHECK (r.pattern.getNumNotes() == 3);
    }
}

TEST_CASE ("A drag held at the edge moves the view on, until it ends", "[two-finger]")
{
    test::ManualGestureClock clock;
    Roll r;
    r.fingers.tap (r.at (1.0, 0));
    REQUIRE (r.pattern.getNumNotes() == 1);
    const auto start = [&r] { return r.pattern.getNote (0).getStart(); };
    const auto x = [&r] { return r.viewport.getViewPositionX(); };
    const auto y = r.at (1.0, 0).y;
    const juce::Point<float> atEdge { (float) r.viewport.getViewWidth() - 8.0f, y };

    r.fingers.down (0, r.at (1.0, 0));
    waitFor (late);
    CHECK (x() == 0);   // it lies there, but has not been brought there
    r.fingers.move (0, atEdge);
    const auto brought = start();
    waitFor (320);

    SECTION ("the note keeps up with the finger, which is still")
    {
        CHECK (x() > 60);
        CHECK (start() > brought);
        r.fingers.liftHere (0);
        const auto there = x();
        waitFor (320);
        CHECK (x() == there);
        r.undo.undo();   // one step
        CHECK (start() == 1.0);
    }

    SECTION ("a second finger ends it")
    {
        r.fingers.down (1, r.at (3.0, 0));
        const auto there = x();
        waitFor (320);
        CHECK (x() == there);
        CHECK (start() == 1.0);
        r.fingers.up (1, r.at (3.0, 0));
        r.fingers.up (0, atEdge);
    }

    SECTION ("Esc ends it")
    {
        r.roll.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        const auto there = x();
        waitFor (320);
        CHECK (x() == there);
        CHECK (start() == 1.0);
        r.fingers.up (0, atEdge);
    }

    SECTION ("back from the edge it stops")
    {
        r.fingers.slide (0, { atEdge.x - 300.0f - r.fingers.onGlass[0].x, 0.0f });
        const auto there = x();
        waitFor (320);
        CHECK (x() == there);
        r.fingers.liftHere (0);
    }
}

// Laid along a drag, clips of one pattern touch, and all of them follow its
// length. Growing it used to be refused, without a word, as soon as any of
// them had a neighbour.
TEST_CASE ("The bar's length handle makes a clip longer beside others of its pattern", "[two-finger]")
{
    test::ManualGestureClock clock;
    Grid g ({ 0.0, 4.0, 8.0 });

    SECTION ("the last has room: it grows, and the others play what they did")
    {
        g.fingers.tap (g.at (9.0));
        g.playlist.beginLengthGesture();
        g.playlist.dragLengthBy (Grid::barPixels);
        CHECK (g.lengthAt (8.0) == 8.0);
        g.playlist.dragLengthBy (Grid::barPixels * 2.0f);
        g.playlist.endLengthGesture();
        CHECK (g.lengthAt (8.0) == 12.0);
        CHECK (g.lengthAt (0.0) == 4.0);
        CHECK (g.lengthAt (4.0) == 4.0);
        CHECK (g.news == 0);
        g.undo.undo();   // one step
        CHECK (g.lengthAt (8.0) == 4.0);
    }

    SECTION ("the first has none: nothing changes, and it says so, once")
    {
        g.fingers.tap (g.at (1.0));
        const auto before = g.song.state.createCopy();
        g.playlist.beginLengthGesture();
        g.playlist.dragLengthBy (Grid::barPixels);
        g.playlist.dragLengthBy (Grid::barPixels * 2.0f);
        g.playlist.endLengthGesture();
        CHECK (g.song.state.isEquivalentTo (before));
        CHECK (g.news == 1);
    }

    SECTION ("back where it began, it is as it was")
    {
        g.fingers.tap (g.at (9.0));
        g.playlist.beginLengthGesture();
        g.playlist.dragLengthBy (Grid::barPixels);
        g.playlist.dragLengthBy (0.0f);
        g.playlist.endLengthGesture();

        for (const double start : { 0.0, 4.0, 8.0 })
            CHECK (g.lengthAt (start) == 4.0);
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

    // And with both up, one finger taps again.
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

        twoFingersFrom ({ 600.0f, firstRow + rowHeight * 0.5f });   // empty grid: moves the view
        twoFingersFrom ({ (float) app::PlaylistComponent::labelWidth + 15.0f, firstRow + rowHeight * 0.5f });   // the clip, not selected: so too
        twoFingersFrom ({ 17.0f, firstRow + rowHeight - 11.0f });    // the row's mute
        twoFingersFrom (app::isTouchUi ? juce::Point<float> { (float) app::PlaylistComponent::labelWidth - 28.0f, firstRow + rowHeight * 0.5f }
                                       : juce::Point<float> { 82.0f, firstRow + rowHeight - 11.0f });    // its volume

        // And one finger tapped on its own paints.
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

TEST_CASE ("A double tap on the pencil changes the playlist's tool, or undoes", "[two-finger]")
{
    using Does = app::PencilTapTarget::Does;
    using Tool = app::PlaylistComponent::Tool;
    test::ManualGestureClock clock;
    Grid g ({ 8.0 });
    int undone = 0;
    g.playlist.onUndo = [&undone] { ++undone; };

    // One that is not on the screen hears nothing.
    app::PencilTapTarget::tapped (Does::swapTools);
    CHECK (g.playlist.getTool() == Tool::paint);

    test::WindowlessComponent window;
    window.setBounds (0, 0, 900, 400);
    window.addAndMakeVisible (g.viewport);
    window.setVisible (true);
    window.addToDesktop (0);

    app::PencilTapTarget::tapped (Does::swapTools);
    CHECK (g.playlist.getTool() == Tool::select);
    app::PencilTapTarget::tapped (Does::swapTools);
    CHECK (g.playlist.getTool() == Tool::paint);
    app::PencilTapTarget::tapped (Does::nothing);
    CHECK (g.playlist.getTool() == Tool::paint);
    app::PencilTapTarget::tapped (Does::undo);
    CHECK (undone == 1);

    // The eraser, until the next. (What it does to a drag is only so in a
    // touch build: SelectionModifiers.h.)
    juce::Button* eraser = nullptr;

    for (auto* child : g.playlist.getChildren())
        if (auto* button = dynamic_cast<juce::Button*> (child); button != nullptr && button->getTitle() == TRANS ("Eraser"))
            eraser = button;

    REQUIRE (eraser != nullptr);
    app::PencilTapTarget::tapped (Does::swapEraser);
    CHECK (eraser->getToggleState());
    app::PencilTapTarget::tapped (Does::swapEraser);
    CHECK (! eraser->getToggleState());

    // Another editor in front has it, unless the pencil was last here; and
    // from a window with no editor in it nobody has.
    juce::Component front;
    window.addAndMakeVisible (front);
    front.setBounds (0, 0, 10, 10);
    int inFront = 0;
    const app::PencilTapTarget other (front, [&inFront] (Does) { ++inFront; });
    app::PencilTapTarget::tapped (Does::undo);
    CHECK (inFront == 1);
    app::PencilTapTarget::pencilTouched (&g.playlist);
    app::PencilTapTarget::tapped (Does::undo);
    CHECK (undone == 2);
    CHECK (inFront == 1);

    test::WindowlessComponent elsewhere;
    elsewhere.setBounds (0, 0, 100, 100);
    elsewhere.setVisible (true);
    elsewhere.addToDesktop (0);
    app::PencilTapTarget::pencilTouched (&elsewhere);
    app::PencilTapTarget::tapped (Does::undo);
    CHECK (undone == 2);
    CHECK (inFront == 1);
    app::PencilTapTarget::pencilTouched (nullptr);
    window.removeAllChildren();
}
