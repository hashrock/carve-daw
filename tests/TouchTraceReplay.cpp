// spec/touch.qnt's traces, done again on the app's own playlist.
//
// The spec says what a finger's press begins and what takes it back, in every
// order of two fingers, the 80 ms wait, the long press, the volume's fader
// coming up and going, Esc and another song. Here each trace's fingers are
// put on a real PlaylistComponent in a window, with the real TwoFingerScroll,
// VolumeFaderPopup and LongPressAsRightClick, and after each step the song,
// how much there is to undo, whose fader is up and whether a hold is a long
// press are what the spec says.
//
// The first finger goes through JUCE's own dispatch (WindowlessPeer), which
// is what says who hears of a press whose component goes. JUCE has one
// source on a desktop, so the second is dispatched here by hand, as JUCE
// would, and the two places that ask a source's number are told of it.

#include <functional>
#include <map>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "ManualGestureClock.h"
#include "MessagePump.h"
#include "WindowlessPeer.h"
#include "app/FaderTaper.h"
#include "app/LongPress.h"
#include "app/PlaylistComponent.h"
#include "app/TouchSettings.h"
#include "app/TouchUi.h"
#include "app/VolumeFaderPopup.h"

using namespace carve;

namespace
{
int itfInt (const juce::var& v)  { return v["#bigint"].toString().getIntValue(); }

// A Quint map with whole numbers for keys.
juce::var at (const juce::var& map, int key)
{
    for (const auto& pair : *map["#map"].getArray())
        if (itfInt (pair[0]) == key)
            return pair[1];

    return {};
}

// Past the wait and well short of the long press; and past that too, from
// wherever in a press it is begun.
constexpr int pastWait = app::FirstFingerWait::waitMs + 40;
constexpr int pastLongPress = 620;

struct Replay
{
    Replay()
    {
        // Two presses in a row are two, however soon: a double click is
        // another gesture.
        juce::MouseEvent::setDoubleClickTimeout (0);

        window.setBounds (0, 0, width, 700);
        viewport.setBounds (0, 0, width, 600);
        away.setBounds (0, 600, width, 100);
        window.addAndMakeVisible (viewport);
        window.addAndMakeVisible (away);
        window.setVisible (true);
        window.addToDesktop (0);

        viewport.setViewedComponent (&playlist, false);
        open();
        playlist.setUsesVolumePopup (true);
        playlist.setTool (app::PlaylistComponent::Tool::paint);
        playlist.hostViewportResized();

        playlist.getTwoFingerScroll().identify = [] (const juce::MouseEvent& e)
        {
            return std::optional (app::TwoFingerScroll::Finger { juce::roundToInt (e.orientation), app::TwoFingerScroll::Kind::finger });
        };
        playlist.getTwoFingerScroll().onPinch = nullptr;   // the zoom is not the spec's either
        playlist.showFingerMenu = [] (const auto&, const auto&, auto) {};
        playlist.onUndo = [this] { undo.undo(); };
        longPress.anotherFingerIsDown = [this] { return second.isDown; };
        juce::Desktop::getInstance().addGlobalMouseListener (&longPress);
    }

    ~Replay()
    {
        touch (first, false);
        juce::Desktop::getInstance().removeGlobalMouseListener (&longPress);
        viewport.setViewedComponent (nullptr, false);
        window.removeAllChildren();
        juce::MouseEvent::setDoubleClickTimeout (400);
        app::touchsettings::set ({});
    }

    // What the trace's user has set, for all of it.
    static void setUp (const juce::var& state)
    {
        using namespace app::touchsettings;
        const auto drags = state["drags"].toString();
        set ({ drags == "paint" ? PenDrag::draw : drags == "band" ? PenDrag::range : PenDrag::view,
               (bool) state["asks"] ? Hold::menu : Hold::deletes });
    }

    // Another song, as MainComponent::loadSong hands it over.
    void open()
    {
        song = model::Song::create ("Test");

        for (int i = 0; i < 4; ++i)
        {
            auto track = song.addGenerator ("Track " + juce::String (i), model::Generator::synthType, nullptr);
            track.addPattern ("A", 4.0, nullptr);
        }

        song.getPlaylist().addClip (song.getGenerator (clipRow), song.getGenerator (clipRow).getPattern (0), clipBar * 4.0, nullptr);
        playlist.setSong (song);
        playlist.setSelection (song.getGenerator (paintRow).getId(), song.getGenerator (paintRow).getPattern (0).getId());
        undo.clearUndoHistory();
        for (auto& row : levels)
            row.clear();

        for (int row = 0; row < 2; ++row)
            levels[row][0] = song.getGenerator (row).getVolumeDb();
    }

    void press (int finger, const juce::String& place)
    {
        auto& f = finger == 0 ? first : second;
        f.place = place;
        f.at = pointOf (place);

        if (finger == 0)
        {
            staysOnClip = place == "clip" && app::touchsettings::current().penDrag == app::touchsettings::PenDrag::draw && ! clipIsSelected;
            back = false;
            touch (f.at, true);
            return;
        }

        second.isDown = true;
        second.pressedAt = second.at;
        second.on = window.getComponentAt (second.at);

        if (auto* popup = dynamic_cast<app::VolumeFaderPopup*> (second.on.getComponent()))
        {
            // VolumeFaderPopup::mouseDown, for a source numbered 1.
            const auto dismiss = popup->onDismiss;
            dismiss (true);
        }
        else
            second.on->mouseDown (eventOfSecond (false));

        // LongPressAsRightClick::mouseDown of a second finger calls the
        // first one's off, as a lift does.
        longPress.mouseUp (eventOfSecond (false));
    }

    void move (int finger)
    {
        auto& f = finger == 0 ? first : second;
        // A drawing begun on the clip stays within it, where there is no room
        // for another: what it would do past its end is not the spec's.
        if (finger == 0 && staysOnClip)
        {
            f.at.x += std::exchange (back, ! back) ? -13.0f : 13.0f;
            touch (f.at, true);
            return;
        }

        // One bar on for a clip, a notch down for a fader: each too far for
        // a tap (FingerTaps::maxMovement).
        f.at += f.place == "grid" || f.place == "clip" ? juce::Point<float> (barPixels, 0.0f) : juce::Point<float> (0.0f, 13.0f);

        if (finger == 0)
            touch (f.at, true);
        else if (second.on != nullptr)
            second.on->mouseDrag (eventOfSecond (true));
    }

    void lift (int finger)
    {
        if (finger == 0)
        {
            touch (first.at, false);
            return;
        }

        second.isDown = false;

        if (second.on != nullptr)
            second.on->mouseUp (eventOfSecond (false));

        second.on = nullptr;
    }

    void turn()  { window.setSize (window.getWidth() == width ? width + 40 : width, 700); }

    // Time goes by only here, so a press is as long as the trace has it.
    void waitFor (int ms)
    {
        clock.pass (ms);
        test::deliverMessages();
    }

    void compare (const juce::var& state)
    {
        // Fingers scroll, and where to is not the spec's, nor how long for.
        playlist.getTwoFingerScroll().stopView();
        viewport.setViewPosition (0, 0);

        const auto& doc = state["doc"];
        int painted = 0;
        std::vector<double> clips;

        for (const auto& clip : song.getPlaylist().getClips())
        {
            if (clip.getGeneratorId() == song.getGenerator (clipRow).getId())
                clips.push_back (clip.getStart());
            else
                ++painted;
        }

        CHECK (painted == itfInt (doc["clips"]));
        CHECK (clips.size() == ((bool) doc["clip"] ? 1u : 0u));

        if (! clips.empty())
            CHECK (juce::roundToInt (clips.front()) == (clipBar + itfInt (doc["at"])) * 4);

        // The spec counts a fader's steps down, whatever each is in dB: a
        // level it has been at before is the same dB again.
        for (int row = 0; row < 2; ++row)
        {
            INFO ("volume of row " << row);
            const auto level = itfInt (at (doc["vol"], row));
            const auto db = song.getGenerator (row).getVolumeDb();

            if (level >= lastLevel[row])
                CHECK (std::abs (db - levels[row][level]) < 1.0e-3f);
            else
                CHECK (db < levels[row][lastLevel[row]]);

            levels[row][level] = db;
            lastLevel[row] = level;
        }

        CHECK (undo.getUndoDescriptions().size() == itfInt (state["undoSteps"]));
        const auto* popup = playlist.getVolumePopup();
        const auto row = itfInt (state["popup"]);
        REQUIRE ((popup != nullptr) == (row >= 0));

        if (popup != nullptr)
            CHECK (popup->getGeneratorId() == song.getGenerator (row).getId());

        CHECK (app::wantsLongPress (&playlist) != (bool) state["noLongPress"]);
    }

    struct Finger
    {
        juce::Point<float> at, pressedAt;
        juce::String place;
        bool isDown = false;
        juce::Component::SafePointer<juce::Component> on;
    };

    static constexpr int width = 1500, clipRow = 2, paintRow = 3, clipBar = 5;
    static constexpr float firstRow = (float) app::PlaylistComponent::fullHeaderHeight;
    static constexpr float rowHeight = (float) app::PlaylistComponent::wideRowHeight;

    // Where in the window a place is now.
    juce::Point<float> pointOf (const juce::String& place)
    {
        const auto inBar = [this] (int bar, int row)
        {
            const juce::Point<float> p ((float) app::PlaylistComponent::labelWidth + ((float) bar + 0.4f) * barPixels, firstRow + ((float) row + 0.5f) * rowHeight);
            return window.getLocalPoint (&playlist, p);
        };

        if (place == "away")
            return { (float) width - 100.0f, 650.0f };

        if (place == "fader")
        {
            auto& fader = playlist.getVolumePopup()->getFader();
            return window.getLocalPoint (&fader, fader.getLocalBounds().getCentre().toFloat());
        }

        if (place == "grid")
        {
            // Past all that has been painted, clear of the fader.
            int bar = clipBar;

            for (const auto& clip : song.getPlaylist().getClips())
                if (clip.getGeneratorId() == song.getGenerator (paintRow).getId())
                    bar = std::max (bar, juce::roundToInt (clip.getStart() / 4.0) + 1);

            return inBar (bar, paintRow);
        }

        if (place == "clip")
        {
            for (const auto& clip : song.getPlaylist().getClips())
                if (clip.getGeneratorId() == song.getGenerator (clipRow).getId())
                    return inBar (juce::roundToInt (clip.getStart() / 4.0), clipRow);

            FAIL ("no clip to press");
        }

        const auto top = firstRow + (place == "knob1" ? rowHeight : 0.0f);
        const auto knob = app::isTouchUi ? juce::Point<float> ((float) app::PlaylistComponent::labelWidth - 28.0f, top + rowHeight * 0.5f)
                                         : juce::Point<float> (82.0f, top + rowHeight - 11.0f);
        return window.getLocalPoint (&playlist, knob);
    }

    void touch (juce::Point<float> p, bool isDown)
    {
        window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, p,
                                            isDown ? juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier) : juce::ModifierKeys(),
                                            0.0f, 0.0f, juce::Time::currentTimeMillis());
    }
    void touch (const Finger& f, bool isDown)  { touch (f.at, isDown); }

    juce::MouseEvent eventOfSecond (bool dragged)
    {
        auto* on = second.on != nullptr ? second.on.getComponent() : &window;
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), on->getLocalPoint (&window, second.at),
                 juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, on, on, now,
                 on->getLocalPoint (&window, second.pressedAt), now, 1, dragged };
    }

    test::ManualGestureClock clock;   // before all it times
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    test::WindowlessComponent window;
    juce::Viewport viewport;
    juce::Component away;
    app::PlaylistComponent playlist { undo };
    app::LongPressAsRightClick longPress;
    Finger first, second;
    std::map<int, float> levels[2];
    int lastLevel[2] = { 0, 0 };
    bool staysOnClip = false, back = false;
    bool clipIsSelected = false;   // before the step, by the spec
    float barPixels = 56.0f;   // at the zoom it opens at
};

void replay (const juce::Array<juce::var>& states)
{
    Replay r;
    Replay::setUp (states[0]);

    for (int i = 1; i < states.size(); ++i)
    {
        const auto& state = states[i];
        const auto action = state["lastAction"]["name"].toString();
        const auto place = state["lastAction"]["place"].toString();
        const auto finger = itfInt (state["lastAction"]["finger"]);
        r.clipIsSelected = states[i - 1]["selected"].toString() == "clip";
        INFO ("step " << i << " (" << action << " " << finger << " " << place << ")");

        if (action == "press")
            r.press (finger, place);
        else if (action == "move")
            r.move (finger);
        else if (action == "lift")
            r.lift (finger);
        else if (action == "wait")
            r.waitFor (pastWait);
        else if (action == "longPress")
            r.waitFor (pastLongPress);
        else if (action == "escape")
            r.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
        else if (action == "turn")
            r.turn();
        else if (action == "song")
        {
            r.open();
            r.lastLevel[0] = r.lastLevel[1] = 0;
        }
        else
            FAIL ("an action the replay does not know");

        r.compare (state);
    }

    // A press nothing is timed on (nor by OneFinger, `pressed`) stays that, however long it is held: no
    // ring over the window, and no right click where one would do something.
    const auto& last = states.getReference (states.size() - 1);

    if ((bool) at (last["down"], 0) && last["timing"].toString().isEmpty() && ! (bool) last["held"]
        && last["phase"].toString() != "pressed" && (r.first.place == "grid" || r.first.place == "clip"))
    {
        INFO ("held after the last step");
        const auto shown = r.window.getNumChildComponents();
        r.waitFor (pastLongPress / 2);
        CHECK (r.window.getNumChildComponents() == shown);
        r.waitFor (pastLongPress / 2);
        r.compare (last);
    }
}
} // namespace

TEST_CASE ("Quint traces of fingers replay on the app's own playlist", "[quint][touch-trace]")
{
    const auto files = juce::File (CARVE_TRACES_DIR).getChildFile ("touch").findChildFiles (juce::File::findFiles, false, "*.itf.json");
    REQUIRE (! files.isEmpty());

    for (const auto& file : files)
    {
        INFO (file.getFileName());
        const auto trace = juce::JSON::parse (file);
        REQUIRE (trace["states"].getArray() != nullptr);
        replay (*trace["states"].getArray());
    }
}
