// The selected track's strip beside the playlist, and what the playlist's row
// names do for it: their meters, and a click that lets go of the clips.

#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "ManualGestureClock.h"
#include "MessagePump.h"
#include "WindowlessPeer.h"
#include "app/ChosenFile.h"
#include "app/ClipPropertiesPanel.h"
#include "app/FaderTaper.h"
#include "app/KnobFlow.h"
#include "app/LongPress.h"
#include "app/PlaylistComponent.h"
#include "app/PlaylistEmptyHint.h"
#include "app/TrackLabel.h"
#include "app/TrackPanel.h"
#include "app/VolumeFaderPopup.h"

using namespace carve;
using app::PlaylistComponent;

namespace
{
template <typename Kind>
std::vector<Kind*> allIn (juce::Component& parent)
{
    std::vector<Kind*> found;

    for (auto* child : parent.getChildren())
    {
        if (child == nullptr)
            continue;   // never; clang-tidy cannot tell

        if (auto* kind = dynamic_cast<Kind*> (child))
            found.push_back (kind);

        for (auto* inner : allIn<Kind> (*child))
            found.push_back (inner);
    }

    return found;
}

// The strip's sliders by what they hold: the pan is -1 to 1, a send in dB,
// the fader 0 to 1.
juce::Slider& sliderFrom (juce::Component& panel, double minimum, double maximum)
{
    for (auto* slider : allIn<juce::Slider> (panel))
        if (slider->getMinimum() == minimum && slider->getMaximum() == maximum)
            return *slider;

    FAIL ("no such slider");
    throw std::logic_error ("unreachable");
}

void pump()  { test::deliverMessages(); }

void clickOn (juce::Component& on, juce::Point<float> at, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
{
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent event (juce::Desktop::getInstance().getMainMouseSource(), at, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                  &on, &on, now, at, now, 1, false);
    on.mouseDown (event);
    on.mouseUp (event);
}

// Rows of a synth with a clip every other bar, in a viewport as the app has
// them.
struct Playlist
{
    explicit Playlist (int rows)
    {
        for (int i = 0; i < rows; ++i)
        {
            auto track = song.addGenerator ("Track " + juce::String (i), model::Generator::synthType, nullptr);
            auto pattern = track.addPattern ("A", 4.0, nullptr);

            for (int bar = i % 2; bar < 16; bar += 2)
                song.getPlaylist().addClip (track, pattern, bar * 4.0, nullptr);
        }

        playlist.setSong (song);
        playlist.setUsesVolumePopup (false);   // the tests of it say so
        playlist.setTool (PlaylistComponent::Tool::select);
        playlist.onClipSelectionChanged = [this] (const std::vector<model::PlaylistItem>& items) { selected = (int) items.size(); };
        playlist.onSelectGenerator = [this] (const juce::String& id) { chosen = id; playlist.setSelection (id, {}); };
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (900, 400);
        playlist.hostViewportResized();
    }

    ~Playlist()  { viewport.setViewedComponent (nullptr, false); }


    test::ManualGestureClock clock;   // before all it times
    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    PlaylistComponent playlist { undo };
    juce::Viewport viewport;
    static constexpr int firstRow = PlaylistComponent::fullHeaderHeight;
    int selected = 0;
    juce::String chosen;
};

app::PeakSource at (float gain)
{
    return [gain] (const juce::String&, const void*) { return std::optional (std::pair { gain * 0.5f, gain }); };
}

struct Panel
{
    Panel()
    {
        panel.setSize (210, 500);
        panel.setVisible (true);
        panel.setSong (song);
    }

    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    app::TrackPanel panel { undo };
};
} // namespace

TEST_CASE ("The track panel edits the selected track, and follows it", "[track-panel]")
{
    Panel p;
    auto bass = p.song.addGenerator ("Bass", model::Generator::synthType, nullptr);
    auto keys = p.song.addGenerator ("Keys", model::Generator::synthType, nullptr);
    const auto room = p.song.addReturn ("Room", nullptr);
    pump();

    p.panel.setGenerator (bass.getId());
    auto& pan = sliderFrom (p.panel, -1.0, 1.0);
    pan.setValue (0.5, juce::sendNotificationSync);
    CHECK (bass.getPan() == 0.5f);
    CHECK (keys.getPan() == 0.0f);

    // Changed somewhere else -- the mixer, an undo -- the same control moves:
    // it is not made again, which would take it from under a finger.
    bass.setPan (-0.25f, nullptr);
    CHECK (&sliderFrom (p.panel, -1.0, 1.0) == &pan);
    CHECK (pan.getValue() == -0.25);

    // A send that comes, and goes with an undo.
    auto& send = sliderFrom (p.panel, -60.0, 6.0);
    p.undo.beginNewTransaction();
    bass.setSendGain (room.getId(), -12.0f, &p.undo);
    CHECK (send.getValue() == -12.0);
    p.undo.undo();
    CHECK (send.getValue() == -60.0);

    // Another track; and the first one's pan is let alone.
    p.panel.setGenerator (keys.getId());
    sliderFrom (p.panel, -1.0, 1.0).setValue (1.0, juce::sendNotificationSync);
    CHECK (keys.getPan() == 1.0f);
    CHECK (bass.getPan() == -0.25f);

    // One more return is one more send row.
    const auto before = allIn<juce::Slider> (p.panel).size();
    p.song.addReturn ("Hall", nullptr);
    pump();
    CHECK (allIn<juce::Slider> (p.panel).size() == before + 1);
}

TEST_CASE ("The track panel wires its effects, and outlives its track", "[track-panel]")
{
    Panel p;
    juce::StringArray wired;
    p.panel.onWireEffects = [&wired] (app::EffectSlotList&, const juce::String& ownerId) { wired.add (ownerId); };

    auto bass = p.song.addGenerator ("Bass", model::Generator::synthType, nullptr);
    pump();
    p.panel.setGenerator (bass.getId());
    CHECK (wired.contains (bass.getId()));

    auto* slots = allIn<app::EffectSlotList> (p.panel).at (0);
    const auto empty = slots->getPreferredHeight();
    bass.getEffectChain().addEffect ("compressor", nullptr, nullptr);
    CHECK (slots->getPreferredHeight() == empty + app::EffectSlotList::rowHeight);

    p.undo.beginNewTransaction();
    p.song.removeGenerator (bass, &p.undo);
    pump();
    CHECK (allIn<juce::Slider> (p.panel).empty());

    // Back with an undo, under the same id.
    p.undo.undo();
    pump();
    CHECK (! allIn<juce::Slider> (p.panel).empty());

    // Pictures have nothing to mix.
    const auto pictures = p.song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);
    pump();
    p.panel.setGenerator (pictures.getId());
    CHECK (allIn<juce::Slider> (p.panel).empty());
}

TEST_CASE ("What is recorded from shows over an audio track, and nowhere else", "[track-panel]")
{
    Panel p;
    const auto bass = p.song.addGenerator ("Bass", model::Generator::synthType, nullptr);
    const auto vocal = p.song.addGenerator ("Vocal", model::Generator::audioType, nullptr);
    pump();
    p.panel.setGenerator (vocal.getId());
    CHECK (allIn<app::RecordPanel> (p.panel).empty());   // where nothing can be recorded

    p.panel.setRecordSource ({ [] { return juce::StringArray(); }, [] { return juce::String(); },
                               [] { return juce::String(); }, [] (const juce::String&) {},
                               [] { return 1; }, [] (int) {}, [] { return 0.0; }, [] (double) {},
                               [] { return true; }, [] (bool) {}, [] { return true; }, [] (bool) {},
                               [] { return false; }, [] (bool) {}, [] { return false; }, [] (int) { return 0.0f; } });
    CHECK (allIn<app::RecordPanel> (p.panel).at (0)->isVisible());
    CHECK (p.panel.isShowingRecordPanel());

    p.panel.setGenerator (bass.getId());
    CHECK_FALSE (p.panel.isShowingRecordPanel());
}

TEST_CASE ("A video track's panel turns the video upright and across", "[track-panel][video-shape]")
{
    using Shape = model::Song::VideoShape;
    Panel p;
    const auto bass = p.song.addGenerator ("Bass", model::Generator::synthType, nullptr);
    const auto pictures = p.song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);
    pump();

    const auto shapeSwitches = allIn<app::VideoShapeSwitch> (p.panel);
    REQUIRE (shapeSwitches.size() == 1);
    auto& shapes = *shapeSwitches.front();

    p.panel.setGenerator (bass.getId());
    CHECK (! shapes.isVisible());
    p.panel.setGenerator (pictures.getId());
    CHECK (shapes.isVisible());

    const auto halves = allIn<juce::Button> (shapes);
    REQUIRE (halves.size() == 2);
    auto& hd = *halves[0];
    auto& shorts = *halves[1];
    CHECK (shorts.getToggleState());
    CHECK (! hd.getToggleState());

    if (app::isTouchUi)
        CHECK (hd.getHeight() >= app::touchTarget::minimum);

    // Pressed, it is the song that is written, in one step.
    hd.onClick();
    CHECK (p.song.getVideoShape() == Shape::landscape);
    CHECK (hd.getToggleState());
    CHECK (! shorts.getToggleState());
    hd.onClick();   // on already: no step of its own
    p.undo.undo();
    CHECK (p.song.getVideoShape() == Shape::portrait);
    CHECK (shorts.getToggleState());
}

TEST_CASE ("The track panel's meter asks as the panel, and drops the peak from before", "[track-panel]")
{
    Panel p;
    const auto bass = p.song.addGenerator ("Bass", model::Generator::synthType, nullptr);
    const auto keys = p.song.addGenerator ("Keys", model::Generator::synthType, nullptr);
    pump();

    std::vector<std::pair<juce::String, const void*>> asked;
    const app::PeakSource source = [&asked] (const juce::String& id, const void* reader)
    {
        asked.emplace_back (id, reader);
        return std::optional (std::pair { 0.5f, 0.5f });
    };
    const std::pair<juce::String, const void*> forBass { bass.getId(), &p.panel }, forKeys { keys.getId(), &p.panel };

    p.panel.setGenerator (bass.getId());
    p.panel.updateMeter (source);
    p.panel.updateMeter (source);
    p.panel.setGenerator (keys.getId());
    p.panel.updateMeter (source);
    CHECK (asked == std::vector { forBass, forBass, forBass, forKeys, forKeys });

    // Behind the clip panel it asks nothing.
    asked.clear();
    p.panel.setVisible (false);
    p.panel.updateMeter (source);
    CHECK (asked.empty());
}

TEST_CASE ("A double click on a track with no instrument, or on its clip, asks for the details", "[track-panel]")
{
    Playlist p (1);
    auto audio = p.song.addGenerator ("Vocals", model::Generator::audioType, nullptr);
    const auto take = p.song.getPlaylist().addAudioClip (audio, juce::File ("/no/such/take.wav"), 0.0, 8.0, nullptr);
    p.song.addGenerator ("Pictures", model::Generator::visualSamplerType, nullptr);
    p.playlist.hostViewportResized();

    int details = 0;
    juce::StringArray opened, patterns;
    p.playlist.onShowDetails = [&details] { ++details; };
    p.playlist.onOpenGenerator = [&opened] (const juce::String& id) { opened.add (id); };
    p.playlist.onEditPattern = [&patterns] (const juce::String& id, const juce::String&) { patterns.add (id); };

    const auto doubleClick = [&p] (float x, int row)
    {
        const juce::Point<float> at { x, (float) p.firstRow + (float) PlaylistComponent::wideRowHeight * (float) row + 12.0f };
        const auto now = juce::Time::getCurrentTime();
        clickOn (p.playlist, at);
        p.playlist.mouseDoubleClick ({ juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &p.playlist, &p.playlist, now, at, now, 2, false });
    };
    const auto onName = 40.0f, onClip = (float) PlaylistComponent::labelWidth + 20.0f;

    // The audio clip, alone, whatever else was selected.
    p.playlist.selectFirstClipOf (p.song.getGenerator (0).getId());
    doubleClick (onClip, 1);
    CHECK (details == 1);
    CHECK (p.selected == 1);

    // The track: no clip selected, or the details would show that.
    doubleClick (onName, 1);
    CHECK (details == 2);
    CHECK (p.selected == 0);
    CHECK (p.chosen == audio.getId());

    // Pictures have no window either.
    doubleClick (onName, 2);
    CHECK (details == 3);
    CHECK (opened.isEmpty());

    // An instrument's are as they were: its window, and its pattern's.
    doubleClick (onName, 0);
    doubleClick (onClip, 0);
    CHECK (opened == juce::StringArray { p.song.getGenerator (0).getId() });
    CHECK (patterns == juce::StringArray { p.song.getGenerator (0).getId() });
    CHECK (details == 3);
}

TEST_CASE ("A singer with no voicebank has a button for one over its clips", "[track-panel]")
{
    Playlist p (1);
    auto singer = p.song.addGenerator ("Main", model::Generator::utauType, nullptr);
    p.song.getPlaylist().addClip (singer, singer.addPattern ("A", 4.0, nullptr), 0.0, nullptr);
    pump();

    juce::StringArray asked;
    p.playlist.onGetVoice = [&asked] (const juce::String& id) { asked.add (id); };

    // Along the bottom of its row, beside the names.
    const juce::Point<float> onButton { (float) PlaylistComponent::labelWidth + 20.0f,
                                        (float) (p.firstRow + 2 * PlaylistComponent::wideRowHeight) - 12.0f };
    clickOn (p.playlist, onButton);
    CHECK (asked == juce::StringArray { singer.getId() });
    CHECK (p.chosen == singer.getId());
    CHECK (p.selected == 0);

    // The rack has it too, clear of the pattern's name.
    p.playlist.setRack (true, { { singer.getId(), singer.getPattern (0).getId() } }, 4.0);
    asked.clear();
    clickOn (p.playlist, { onButton.x + 50.0f, (float) p.playlist.headerHeight() + 1.5f * (float) PlaylistComponent::wideRowHeight });
    CHECK (asked.size() == 1);
    p.playlist.setRack (false, {}, 0.0);

    // A right click, which a held finger is too, leaves the clip under it.
    const auto clips = p.song.getPlaylist().getClips().size();
    clickOn (p.playlist, onButton, juce::ModifierKeys::rightButtonModifier);
    CHECK (asked.size() == 1);
    CHECK (p.song.getPlaylist().getClips().size() == clips);

    // The clip is there to press above it, and all of it once there is a voice.
    clickOn (p.playlist, onButton.translated (0.0f, -28.0f));
    CHECK (p.selected == 1);
    clickOn (p.playlist, { 60.0f, onButton.y - 28.0f });
    CHECK (p.selected == 0);
    singer.setVoicebankFolder (juce::File::getCurrentWorkingDirectory(), nullptr);
    clickOn (p.playlist, onButton);
    CHECK (asked.size() == 1);
    CHECK (p.selected == 1);
}

TEST_CASE ("A click on a row's name chooses the track and lets go of the clips", "[track-panel]")
{
    Playlist p (3);
    const auto onFirstClip = juce::Point<float> ((float) PlaylistComponent::labelWidth + 20.0f, (float) p.firstRow + 22.0f);
    const auto onSecondName = juce::Point<float> (60.0f, (float) (p.firstRow + PlaylistComponent::wideRowHeight) + 12.0f);
    const auto onSecondMute = juce::Point<float> (16.0f, (float) (p.firstRow + 2 * PlaylistComponent::wideRowHeight) - 11.0f);

    // Clicking a clip does not choose its track.
    clickOn (p.playlist, onFirstClip);
    CHECK (p.selected == 1);
    CHECK (p.chosen.isEmpty());

    // Mute is not a choice of track either, and keeps the clip.
    clickOn (p.playlist, onSecondMute);
    CHECK (p.song.getGenerator (1).isMuted());
    CHECK (p.selected == 1);

    clickOn (p.playlist, onSecondName);
    CHECK (p.selected == 0);
    CHECK (p.chosen == p.song.getGenerator (1).getId());

    // So Backspace has no clip to delete.
    const auto clips = p.song.getPlaylist().getClips().size();
    p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::backspaceKey));
    CHECK (p.song.getPlaylist().getClips().size() == clips);
}

TEST_CASE ("A double click on empty grid with the select tool places the row's pattern", "[track-panel]")
{
    Playlist p (2);
    const auto x = [] (double beat) { return (float) PlaylistComponent::labelWidth + (float) beat * 14.0f; };
    const auto firstRow = (float) Playlist::firstRow + 30.0f;
    const auto clips = [&p] { return p.song.getPlaylist().getNumClips(); };
    const auto doubleClick = [&p] (juce::Point<float> at)
    {
        clickOn (p.playlist, at);
        clickOn (p.playlist, at);
        const auto now = juce::Time::getCurrentTime();
        p.playlist.mouseDoubleClick ({ juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &p.playlist, &p.playlist, now, at, now, 2, false });
        pump();
    };
    const auto before = clips();
    int opened = 0;
    p.playlist.onEditPattern = [&opened] (const juce::String&, const juce::String&) { ++opened; };

    // The first row's second bar is free. The clip lands on the bar, and is
    // what is selected.
    doubleClick ({ x (5.5), firstRow });
    CHECK (clips() == before + 1);
    CHECK (p.selected == 1);
    CHECK (opened == 0);
    CHECK (p.song.getPlaylist().getClips().back().getStart() == 4.0);

    // On a clip, that one or another, it opens the pattern as ever.
    doubleClick ({ x (5.5), firstRow });
    CHECK (clips() == before + 1);
    CHECK (opened == 1);

    CHECK (p.undo.undo());
    CHECK (clips() == before);

    // The paint tool's clicks are its own: the double click adds nothing to
    // what they did.
    p.playlist.setTool (PlaylistComponent::Tool::paint);
    doubleClick ({ x (13.0), firstRow });
    CHECK (clips() == before + 1);
}

TEST_CASE ("The row meters rise at once, fall slowly, and look at every row", "[track-panel]")
{
    app::RowMeters meters;
    meters.setSize (app::RowMeters::width, 200);
    const juce::Colour grey (0xff2b2b30);
    meters.setRows ({ { "a", 0, 44, 0, grey, true }, { "b", 44, 44, 40, grey, true }, { "v", 128, 44, 0, grey, false } }, grey);

    juce::StringArray asked;
    meters.update ([&asked] (const juce::String& id, const void*)
    {
        asked.add (id);
        return id == "a" ? std::optional (std::pair { 0.1f, 1.0f }) : std::nullopt;
    });
    CHECK (asked == juce::StringArray { "a", "b" });   // the video row makes no sound
    CHECK (meters.getLevelDb ("a") == 0.0f);           // the louder side
    CHECK (meters.getLevelDb ("b") == app::meter::silentDb);

    meters.update ({});
    CHECK (meters.getLevelDb ("a") == -app::meter::decayDb);

    // Only a level that looks different is worth painting.
    CHECK (app::meter::lookOf (-70.0f, 40) == app::meter::lookOf (app::meter::silentDb, 40));
    CHECK (app::meter::lookOf (-20.0f, 40) != app::meter::lookOf (-10.0f, 40));
    CHECK (app::meter::lookOf (0.01f, 40) != app::meter::lookOf (0.0f, 40));

    // A row that has gone takes its level along.
    meters.setRows ({ { "b", 0, 44, 0, grey, true } }, grey);
    CHECK (meters.getLevelDb ("a") == app::meter::silentDb);
}

TEST_CASE ("The playlist paints a part of itself as it paints the whole", "[track-panel]")
{
    Playlist p (6);
    p.song.getGenerator (2).setMuted (true, nullptr);
    p.playlist.setSelection (p.song.getGenerator (1).getId(), {});
    p.playlist.updateMeters (at (0.4f));
    clickOn (p.playlist, { (float) PlaylistComponent::labelWidth + 20.0f, (float) p.firstRow + 22.0f });
    const auto bounds = p.playlist.getLocalBounds();

    juce::Image whole (juce::Image::ARGB, bounds.getWidth(), bounds.getHeight(), true, juce::SoftwareImageType());
    {
        juce::Graphics g (whole);
        p.playlist.paintEntireComponent (g, true);
    }

    // Thirteen pixels at a time, as a moving playhead asks for it.
    juce::Image parts (juce::Image::ARGB, bounds.getWidth(), bounds.getHeight(), true, juce::SoftwareImageType());

    for (int x = 0; x < bounds.getWidth(); x += 13)
    {
        juce::Graphics g (parts);
        g.reduceClipRegion (x, 0, 13, bounds.getHeight());
        p.playlist.paintEntireComponent (g, true);
    }

    // A shape's edge cut by the clip comes out a shade off, no more.
    const auto isApart = [] (juce::Colour a, juce::Colour b)
    {
        return std::abs (a.getRed() - b.getRed()) > 2 || std::abs (a.getGreen() - b.getGreen()) > 2 || std::abs (a.getBlue() - b.getBlue()) > 2;
    };
    int different = 0;

    for (int y = 0; y < bounds.getHeight(); ++y)
        for (int x = 0; x < bounds.getWidth(); ++x)
            different += isApart (whole.getPixelAt (x, y), parts.getPixelAt (x, y)) ? 1 : 0;

    CHECK (different == 0);
}

TEST_CASE ("A row's offset opens on its first clip", "[track-panel]")
{
    Playlist p (2);
    app::ClipPropertiesPanel panel { p.undo };
    panel.setSize (210, 500);
    panel.setSong (p.song);
    p.playlist.onClipSelectionChanged = [&panel, &p] (const std::vector<model::PlaylistItem>& items)
    {
        p.selected = (int) items.size();
        panel.setSelection (items);
    };

    // The second row's first is at bar 2, whatever was selected before.
    clickOn (p.playlist, { (float) PlaylistComponent::labelWidth + 20.0f, (float) p.firstRow + 22.0f });
    REQUIRE (p.playlist.selectFirstClipOf (p.song.getGenerator (1).getId()));
    CHECK (p.selected == 1);
    panel.editOffset();

    auto& offset = sliderFrom (panel, -3600.0, 36000.0);
    CHECK (offset.isVisible());
    CHECK (std::abs (offset.getValue() - 2.0) < 1.0e-6);   // 4 beats at 120

    // A row of pictures has none.
    const auto video = p.song.addGenerator ("Video", model::Generator::visualSamplerType, nullptr);
    p.song.getPlaylist().addVisualClip (video, juce::File ("/nowhere/a.gif"), 0.0, 4.0, nullptr);
    CHECK (! p.playlist.selectFirstClipOf (video.getId()));
}

TEST_CASE ("A file picked and not to be had is not a cancelled chooser", "[chosen-file]")
{
    CHECK (app::claimChosenFiles ({}).missing.isEmpty());
    CHECK (app::claimChosenFiles ({ juce::URL() }).missing.isEmpty());

    const juce::TemporaryFile temp (".txt");
    REQUIRE (temp.getFile().replaceWithText ("x"));
    const auto gone = temp.getFile().getSiblingFile ("not here 1.mp3");
    const auto chosen = app::claimChosenFiles ({ juce::URL (temp.getFile()), juce::URL (gone) });
    CHECK (chosen.files == juce::Array<juce::File> { temp.getFile() });
    CHECK (chosen.missing == juce::StringArray { "not here 1.mp3" });
    CHECK (app::describeMissingChosen (chosen.missing).contains ("not here 1.mp3"));
}

TEST_CASE ("An empty song offers an instrument and a UST to begin with, at any size", "[empty-hint]")
{
    app::PlaylistEmptyHint hint;
    int added = 0, ust = 0;
    hint.onAddGenerator = [&added] (juce::Rectangle<int> area) { added += area.isEmpty() ? 0 : 1; };
    hint.onOpenUst = [&ust] { ++ust; };

    for (const auto [width, height] : { std::pair { 1000, 400 }, { 1000, 160 }, { 420, 300 } })
    {
        hint.setSize (width, height);
        hint.setState (app::PlaylistEmptyHint::State::noGenerators);
        const auto buttons = allIn<juce::TextButton> (hint);
        REQUIRE (buttons.size() == 4);

        for (size_t i = 0; i < buttons.size(); ++i)
        {
            CHECK (buttons[i]->isVisible());
            CHECK (hint.getLocalBounds().contains (buttons[i]->getBounds()));

            for (size_t j = 0; j < i; ++j)
                CHECK (! buttons[i]->getBounds().intersects (buttons[j]->getBounds()));

            if (buttons[i]->onClick)
                buttons[i]->onClick();
        }
    }

    CHECK (added == 3);
    CHECK (ust == 3);
}

namespace
{
// A press on a row's volume knob, held until it is let go or taken back.
struct KnobDrag
{
    KnobDrag (PlaylistComponent& on, juce::Point<float> from) : playlist (on), pressed (from)
    {
        playlist.mouseDown (event (from, {}, false));
    }

    void to (float y, juce::ModifierKeys mods = {})  { playlist.mouseDrag (event ({ pressed.x, y }, mods, true)); }
    void letGo (float y)                             { playlist.mouseUp (event ({ pressed.x, y }, {}, true)); }

    juce::MouseEvent event (juce::Point<float> at, juce::ModifierKeys mods, bool dragged) const
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), at, mods.withFlags (juce::ModifierKeys::leftButtonModifier),
                 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &playlist, &playlist, now, pressed, now, 1, dragged };
    }

    PlaylistComponent& playlist;
    juce::Point<float> pressed;
};

juce::Point<float> knobOf (int row)
{
    const auto top = (float) (Playlist::firstRow + row * PlaylistComponent::wideRowHeight);
    return app::isTouchUi ? juce::Point<float> ((float) PlaylistComponent::labelWidth - 28.0f, top + (float) PlaylistComponent::wideRowHeight * 0.5f)
                          : juce::Point<float> (82.0f, top + (float) PlaylistComponent::wideRowHeight - 11.0f);
}
} // namespace

TEST_CASE ("A row's volume knob is the track's fader", "[track-panel][row-volume]")
{
    Playlist p (3);
    app::TrackPanel panel { p.undo };
    panel.setSize (210, 500);
    panel.setSong (p.song);
    auto track = p.song.getGenerator (1);
    panel.setGenerator (track.getId());
    auto& fader = sliderFrom (panel, 0.0, 1.0);
    const auto before = track.getVolumeDb();
    const auto knob = knobOf (1);

    // Up is louder; the panel's fader follows, and one undo takes back all of
    // the drag. Holding the knob chooses no other track and moves no row.
    KnobDrag drag (p.playlist, knob);
    drag.to (knob.y - 10.0f);
    const auto once = track.getVolumeDb();
    drag.to (knob.y - 20.0f);
    CHECK (once > before);
    CHECK (track.getVolumeDb() > once);
    CHECK (std::abs (fader.getValue() - app::dbToFaderPosition (track.getVolumeDb())) < 1.0e-5);
    drag.letGo (knob.y - 20.0f);
    CHECK (p.song.getGenerator (1).getId() == track.getId());
    CHECK (p.song.getGenerator (0).getVolumeDb() == before);
    CHECK (p.chosen.isEmpty());

    p.undo.undo();
    CHECK (track.getVolumeDb() == before);

    // As the fader moves, the knob starts from there.
    fader.setValue (app::dbToFaderPosition (-20.0f), juce::sendNotificationSync);
    KnobDrag again (p.playlist, knob);
    again.to (knob.y - 1.0f);
    again.letGo (knob.y - 1.0f);
    CHECK (track.getVolumeDb() > -20.0f);
    CHECK (track.getVolumeDb() < -19.0f);
}

TEST_CASE ("A row's volume moves finely, stops at its ends and comes back", "[row-volume]")
{
    Playlist p (2);
    auto track = p.song.getGenerator (0);
    const auto knob = knobOf (0);
    const auto start = app::dbToFaderPosition (track.getVolumeDb());

    // Shift taken up on the way: a tenth of the way from there, no jump.
    KnobDrag drag (p.playlist, knob);
    drag.to (knob.y - 10.0f);
    const auto coarse = app::dbToFaderPosition (track.getVolumeDb());
    drag.to (knob.y - 20.0f, juce::ModifierKeys::shiftModifier);
    const auto fine = app::dbToFaderPosition (track.getVolumeDb());
    CHECK (std::abs ((fine - coarse) - (coarse - start) * 0.1f) < 1.0e-4f);

    drag.to (knob.y - 1000.0f);
    CHECK (std::abs (track.getVolumeDb() - 6.0f) < 1.0e-3f);
    drag.to (knob.y + 1000.0f);
    CHECK (track.getVolumeDb() <= -100.0f);

    // Esc while it is held puts it back.
    CHECK (p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK (std::abs (app::dbToFaderPosition (track.getVolumeDb()) - start) < 1.0e-6f);
    drag.letGo (knob.y);

    // A double click is the default, where the mixer's fader goes back to,
    // in one undo step.
    track.setVolumeDb (-20.0f, nullptr);
    p.playlist.mouseDoubleClick (drag.event (knob, {}, false));
    CHECK (track.getVolumeDb() == model::Generator::defaultVolumeDb);

    app::TrackPanel panel { p.undo };
    panel.setSize (210, 500);
    panel.setSong (p.song);
    panel.setGenerator (track.getId());
    CHECK (std::abs (sliderFrom (panel, 0.0, 1.0).getDoubleClickReturnValue()
                     - app::dbToFaderPosition (track.getVolumeDb())) < 1.0e-6);

    p.undo.undo();
    CHECK (track.getVolumeDb() == -20.0f);
}

TEST_CASE ("A held volume knob is no long press, and a video track has none", "[row-volume]")
{
    Playlist p (1);
    const auto knob = knobOf (0);
    CHECK (app::wantsLongPress (&p.playlist));

    KnobDrag drag (p.playlist, knob);
    CHECK (app::wantsLongPress (&p.playlist));   // still a hold for the row's menu
    drag.to (knob.y - 6.0f);
    CHECK (! app::wantsLongPress (&p.playlist));
    drag.letGo (knob.y - 6.0f);
    CHECK (app::wantsLongPress (&p.playlist));

    auto video = p.song.addGenerator ("Video", model::Generator::visualSamplerType, nullptr);
    const auto volume = video.getVolumeDb();
    KnobDrag none (p.playlist, knobOf (1));
    none.to (knobOf (1).y - 2.0f);
    none.letGo (knobOf (1).y - 2.0f);
    CHECK (video.getVolumeDb() == volume);
    CHECK (p.chosen == video.getId());   // it is the row's name there
}

TEST_CASE ("The volume knob works in Pattern mode too", "[row-volume]")
{
    Playlist p (2);
    p.playlist.setRack (true, {}, 4.0);
    auto track = p.song.getGenerator (0);
    const auto before = track.getVolumeDb();

    // No tempo lane over the rows there.
    const auto knob = knobOf (0).translated (0.0f, -20.0f);
    KnobDrag drag (p.playlist, knob);
    drag.to (knob.y - 12.0f);
    CHECK (track.getVolumeDb() > before);
    CHECK (p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK (track.getVolumeDb() == before);
    drag.letGo (knob.y - 12.0f);
    CHECK (! p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
}

namespace
{
// The fader brought up by a tap on a row's knob.
app::VolumeFaderPopup& tapForFader (Playlist& p, int row)
{
    p.playlist.setUsesVolumePopup (true);
    KnobDrag tap (p.playlist, knobOf (row));
    tap.letGo (knobOf (row).y);
    REQUIRE (p.playlist.getVolumePopup() != nullptr);
    return *p.playlist.getVolumePopup();
}
} // namespace

TEST_CASE ("A tap on the volume knob brings up a fader, and a touch outside puts it away", "[row-volume][volume-popup]")
{
    Playlist p (3);
    auto track = p.song.getGenerator (1);
    const auto before = track.getVolumeDb();
    auto& popup = tapForFader (p, 1);
    CHECK (track.getVolumeDb() == before);
    CHECK (p.chosen.isEmpty());
    CHECK (std::abs (popup.getFader().getValue() - app::dbToFaderPosition (before)) < 1.0e-6);

    // Its own fader moves the track; the track moved elsewhere moves it.
    popup.getFader().setValue (app::dbToFaderPosition (-12.0f), juce::sendNotificationSync);
    CHECK (std::abs (track.getVolumeDb() + 12.0f) < 1.0e-3f);
    track.setVolumeDb (-3.0f, nullptr);
    CHECK (std::abs (popup.getFader().getValue() - app::dbToFaderPosition (-3.0f)) < 1.0e-6);

    // On the panel round the fader nothing goes away; beside it, it does, and
    // no clip is chosen or painted by the same touch.
    const auto box = popup.getBoxBounds();
    CHECK (popup.getComponentAt (box.getCentre()) != &popup);
    const auto outside = box.getTopRight().translated (40, 40);
    REQUIRE (popup.getComponentAt (outside) == &popup);
    const auto clips = p.song.getPlaylist().getItems().size();
    {
        // The press alone: it is gone before the release.
        const auto now = juce::Time::getCurrentTime();
        popup.mouseDown ({ juce::Desktop::getInstance().getMainMouseSource(), outside.toFloat(), juce::ModifierKeys::leftButtonModifier,
                           0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &popup, &popup, now, outside.toFloat(), now, 1, false });
    }
    CHECK (p.playlist.getVolumePopup() == nullptr);
    CHECK (p.song.getPlaylist().getItems().size() == clips);
    CHECK (p.selected == 0);

    // It lets a touch on a knob through: on another's, the fader is that one's.
    auto& first = tapForFader (p, 0);
    const auto other = first.getLocalPoint (&p.playlist, knobOf (2)).toInt();
    CHECK (! first.hitTest (other.x, other.y));
    CHECK (tapForFader (p, 2).getGeneratorId() == p.song.getGenerator (2).getId());

    // Its track gone, so is it.
    p.song.removeGenerator (p.song.getGenerator (2), nullptr);
    CHECK (p.playlist.getVolumePopup() == nullptr);
}

TEST_CASE ("All that is done while the fader is up is one undo", "[row-volume][volume-popup]")
{
    Playlist p (2);
    p.playlist.setUsesVolumePopup (true);
    auto track = p.song.getGenerator (0);
    const auto before = track.getVolumeDb();
    const auto knob = knobOf (0);

    // An edit from before, which the undo must stop short of.
    p.undo.beginNewTransaction();
    track.setPan (0.5f, &p.undo);

    // The finger that brought it up goes on to move it...
    KnobDrag press (p.playlist, knob);
    REQUIRE (p.playlist.getVolumePopup() != nullptr);
    CHECK (! app::wantsLongPress (&p.playlist));   // held still, it is no right click
    press.to (knob.y + 5.0f);
    press.to (knob.y + 30.0f);
    press.letGo (knob.y + 30.0f);
    CHECK (app::wantsLongPress (&p.playlist));
    const auto dragged = track.getVolumeDb();
    CHECK (dragged < before);

    // ...then the fader itself does, and the knob again, and a double tap.
    auto& fader = p.playlist.getVolumePopup()->getFader();
    fader.setValue (app::dbToFaderPosition (-20.0f), juce::sendNotificationSync);
    KnobDrag again (p.playlist, knob);
    again.to (knob.y - 5.0f);
    again.to (knob.y - 20.0f);
    CHECK (track.getVolumeDb() > -20.0f);
    again.letGo (knob.y - 20.0f);
    p.playlist.mouseDoubleClick (again.event (knob, {}, false));
    CHECK (track.getVolumeDb() == model::Generator::defaultVolumeDb);
    CHECK (std::abs (fader.getDoubleClickReturnValue() - app::dbToFaderPosition (model::Generator::defaultVolumeDb)) < 1.0e-6);
    fader.setValue (app::dbToFaderPosition (-9.0f), juce::sendNotificationSync);

    CHECK (p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK (p.playlist.getVolumePopup() == nullptr);

    // What comes after is a step of its own.
    track.setPan (-0.5f, &p.undo);
    p.undo.undo();
    CHECK (track.getPan() == 0.5f);
    CHECK (std::abs (track.getVolumeDb() + 9.0f) < 1.0e-3f);
    p.undo.undo();
    CHECK (track.getVolumeDb() == before);
    CHECK (track.getPan() == 0.5f);

    // Up and away with nothing moved is no step.
    p.undo.clearUndoHistory();
    tapForFader (p, 0);
    p.playlist.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey));
    CHECK (! p.undo.canUndo());
}

TEST_CASE ("A second finger takes back what the first did to the volume", "[row-volume][volume-popup]")
{
    Playlist p (2);
    p.playlist.setUsesVolumePopup (true);
    auto track = p.song.getGenerator (0);
    const auto before = track.getVolumeDb();
    const auto knob = knobOf (0);

    KnobDrag press (p.playlist, knob);
    press.to (knob.y - 5.0f);
    press.to (knob.y - 30.0f);
    p.playlist.getVolumePopup()->onDismiss (true);
    CHECK (track.getVolumeDb() == before);
    CHECK (p.playlist.getVolumePopup() == nullptr);
    press.to (knob.y - 60.0f);
    CHECK (track.getVolumeDb() == before);
    press.letGo (knob.y - 60.0f);
    CHECK (! p.undo.canUndo());

    // With the fader up already, only that press is taken back.
    tapForFader (p, 0).getFader().setValue (app::dbToFaderPosition (-15.0f), juce::sendNotificationSync);
    KnobDrag again (p.playlist, knob);
    again.to (knob.y - 5.0f);
    again.to (knob.y - 30.0f);
    p.playlist.getVolumePopup()->onDismiss (true);
    CHECK (std::abs (track.getVolumeDb() + 15.0f) < 1.0e-3f);
}

TEST_CASE ("A modelled instrument's track is labelled short, and only as the app named it", "[track-panel]")
{
    CHECK (app::trackLabel ("Modelled Piano 3") == "MPiano 3");
    CHECK (app::trackLabel ("Modelled Bass 12") == "MBass 12");
    CHECK (app::trackLabel ("Modelled Voice (JP) 1") == "MVoc JP 1");
    CHECK (app::trackLabel ("Modelled Voice (EN) 2") == "MVoc EN 2");

    for (const auto* asTyped : { "Modelled Piano", "Modelled Piano solo", "Modelled Piano 3b", "Slate Synth 1", "" })
        CHECK (app::trackLabel (asTyped) == asTyped);
}

namespace
{
// The playlist in a window of its own, on no screen, pressed the way the
// system presses one: through the window's peer, so what JUCE tells the
// component, and the listener that times long presses, is what it tells the
// app -- even of a press whose component goes away under it.
struct PressedWindow
{
    explicit PressedWindow (Playlist& p) : playlist (p.playlist), clock (p.clock)
    {
        window.setBounds (0, 0, 900, 400);
        window.addAndMakeVisible (p.viewport);
        window.setVisible (true);
        window.addToDesktop (0);
        juce::Desktop::getInstance().addGlobalMouseListener (&longPress);
    }

    ~PressedWindow()
    {
        lift();
        juce::Desktop::getInstance().removeGlobalMouseListener (&longPress);
        window.removeAllChildren();
    }

    void press (juce::Point<float> at)   { touch (at, juce::ModifierKeys::leftButtonModifier); }
    void lift()                          { touch (last, {}); }

    // The finger down, wherever it has moved to, or up.
    void touch (juce::Point<float> at, juce::ModifierKeys mods)
    {
        last = at;
        window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at, mods, 0.0f, 0.0f,
                                            juce::Time::currentTimeMillis());
    }

    // Held for this long; whether anything was put over the window, which is
    // what the long press's ring is.
    bool ringWhileHeld (int ms)
    {
        const auto before = window.getNumChildComponents();
        bool seen = false;
        for (int held = 0; held < ms; held += 10)
        {
            clock.pass (10);
            seen = seen || window.getNumChildComponents() > before;
        }
        return seen;
    }

    juce::Point<float> inWindow (const juce::Component& c, juce::Point<float> at) const  { return window.getLocalPoint (&c, at); }

    struct Window : test::WindowlessComponent
    {
        void mouseDown (const juce::MouseEvent&) override  { ++presses; }
        int presses = 0;
    };

    PlaylistComponent& playlist;
    test::ManualGestureClock& clock;
    app::LongPressAsRightClick longPress;
    Window window;
    juce::Point<float> last;
};
} // namespace

TEST_CASE ("The touch that puts the volume's fader away begins nothing until it is lifted", "[row-volume][volume-popup]")
{
    Playlist p (3);
    p.playlist.setUsesVolumePopup (true);
    PressedWindow w (p);
    auto track = p.song.getGenerator (0);
    const auto before = track.getVolumeDb();
    const auto clips = p.song.getPlaylist().getItems().size();
    p.undo.clearUndoHistory();

    // A tap on the knob, and the fader taken hold of and moved, held as long
    // as anybody likes.
    w.press (w.inWindow (p.playlist, knobOf (0)));
    w.lift();
    REQUIRE (p.playlist.getVolumePopup() != nullptr);
    auto& popup = *p.playlist.getVolumePopup();
    const auto onFader = w.inWindow (popup.getFader(), popup.getFader().getLocalBounds().getCentre().toFloat());
    w.press (onFader);
    w.touch (onFader.translated (0.0f, 30.0f), juce::ModifierKeys::leftButtonModifier);
    CHECK (! w.ringWhileHeld (300));
    w.lift();
    const auto moved = track.getVolumeDb();
    CHECK (moved < before);

    // Held on the panel round the fader: there is no menu there to wait for.
    w.press (w.inWindow (popup, popup.getBoxBounds().getTopLeft().toFloat().translated (6.0f, 6.0f)));
    CHECK (! w.ringWhileHeld (300));
    w.lift();
    REQUIRE (p.playlist.getVolumePopup() != nullptr);

    // Outside it, on a clip: the fader goes at once. The finger stays, moves
    // about and is lifted, and none of it is a press on anything.
    const auto outside = w.inWindow (popup, popup.getBoxBounds().getTopRight().toFloat().translated (60.0f, 60.0f));
    w.press (outside);
    CHECK (p.playlist.getVolumePopup() == nullptr);
    CHECK (! w.ringWhileHeld (700));
    w.touch (outside.translated (50.0f, 20.0f), juce::ModifierKeys::leftButtonModifier);
    CHECK (! w.ringWhileHeld (200));
    w.lift();
    CHECK (! w.ringWhileHeld (700));
    CHECK (w.window.presses == 0);
    CHECK (p.selected == 0);
    CHECK (p.song.getPlaylist().getItems().size() == clips);
    CHECK (track.getVolumeDb() == moved);

    // One undo for all of it.
    REQUIRE (p.undo.canUndo());
    p.undo.undo();
    CHECK (track.getVolumeDb() == before);
    CHECK (! p.undo.canUndo());

    // The next press is one again, long and all.
    w.press (outside);
    CHECK (w.ringWhileHeld (400));
    w.lift();
}

TEST_CASE ("The volume's fader stays inside the window, clear of the knob", "[row-volume][volume-popup]")
{
    using app::VolumeFaderPopup;
    const juce::Rectangle<int> window (0, 0, 1180, 820);

    for (int y : { 0, 60, 300, 700, 800 })
    {
        const juce::Rectangle<int> cell (0, y, PlaylistComponent::labelWidth, PlaylistComponent::wideRowHeight);
        const auto box = VolumeFaderPopup::placeBox (window, cell);
        INFO ("row at " << y);
        CHECK (window.contains (box));
        CHECK (box.getX() > cell.getRight());
        CHECK (box.getHeight() >= 160);
    }

    // A name at the right edge: turned back inside.
    CHECK (window.contains (VolumeFaderPopup::placeBox (window, { 1100, 300, 80, 44 })));

    // Pattern mode has it too, over rows that sit higher.
    Playlist p (2);
    p.playlist.setRack (true, {}, 4.0);
    p.playlist.setUsesVolumePopup (true);
    const auto knob = knobOf (1).translated (0.0f, -20.0f);
    KnobDrag tap (p.playlist, knob);
    tap.letGo (knob.y);
    REQUIRE (p.playlist.getVolumePopup() != nullptr);
    CHECK (p.playlist.getVolumePopup()->getGeneratorId() == p.song.getGenerator (1).getId());
    p.playlist.setRack (false, {}, 4.0);
    CHECK (p.playlist.getVolumePopup() == nullptr);
}

TEST_CASE ("A mouse on the volume knob brings up no fader", "[row-volume][volume-popup]")
{
    if (app::isTouchUi)
        return;

    juce::UndoManager undo;
    auto song = model::Song::create ("Test");
    song.addGenerator ("Track", model::Generator::synthType, nullptr);
    PlaylistComponent playlist { undo };
    playlist.setSong (song);
    KnobDrag tap (playlist, knobOf (0));
    tap.letGo (knobOf (0).y);
    CHECK (playlist.getVolumePopup() == nullptr);
}

TEST_CASE ("The ruler is tall enough to press, and gives way where the window is short", "[track-panel]")
{
    Playlist p { 4 };
    CHECK (p.playlist.headerHeight() == PlaylistComponent::fullHeaderHeight);
    CHECK (PlaylistComponent::tallRulerHeight >= app::forTouch (24, app::touchTarget::minimum));

    // Near its bottom, just over the first row: a seek, and no row is chosen.
    std::vector<double> sought;
    p.playlist.onSeek = [&sought] (double beat) { sought.push_back (beat); };
    clickOn (p.playlist, { (float) PlaylistComponent::labelWidth + 8.0f * 14.0f, (float) p.firstRow - 3.0f });
    CHECK (sought == std::vector { 8.0 });
    CHECK (p.selected == 0);

    p.viewport.setSize (900, 200);
    p.playlist.hostViewportResized();
    CHECK (p.playlist.headerHeight() < PlaylistComponent::fullHeaderHeight);
    clickOn (p.playlist, { (float) PlaylistComponent::labelWidth + 20.0f, (float) p.playlist.headerHeight() + 4.0f });
    CHECK (p.selected == 1);

    p.viewport.setSize (900, 400);
    p.playlist.hostViewportResized();
    CHECK (p.playlist.headerHeight() == PlaylistComponent::fullHeaderHeight);
}

TEST_CASE ("A clip's chevron is a finger's button on a touch screen, and leaves half of a narrow clip", "[playlist]")
{
    using app::PlaylistComponent;

    for (const bool forFinger : { false, true })
    {
        CHECK (PlaylistComponent::menuButtonWidthFor (29.0f, forFinger) == 0.0f);
        CHECK (PlaylistComponent::menuButtonWidthFor (30.0f, forFinger) == 15.0f);
    }

    CHECK (PlaylistComponent::menuButtonWidthFor (56.0f, true) == 28.0f);
    CHECK (PlaylistComponent::menuButtonWidthFor (224.0f, true) == (float) app::touchTarget::minimum);
    CHECK (PlaylistComponent::menuButtonWidthFor (224.0f, false) == 15.0f);
}

namespace
{
struct SomeKnob : app::KnobParameter
{
    float getNormalisedValue() const override                    { return value; }
    void setNormalisedValue (float v) override                   { value = v; }
    std::optional<float> getNormalisedDefault() const override   { return 0.5f; }
    bool isBipolar() const override                              { return false; }
    juce::String getValueText() const override                   { return juce::String (value); }

    float value = 0.5f;
};

// How far the view a panel scrolls by went, as a finger landed at `at` in it
// and moved up. JUCE scrolls so for a touch alone, which a machine that tests
// has none of: here for the mouse too.
int scrolledBy (juce::Component& panel, juce::Viewport& view, const juce::Component& on, juce::Point<float> at)
{
    test::WindowlessComponent window;
    window.setBounds (panel.getLocalBounds());
    window.addAndMakeVisible (panel);
    window.setVisible (true);
    window.addToDesktop (0);
    view.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::all);

    // Into sight, with room to scroll either way.
    const auto inContent = view.getViewedComponent()->getLocalPoint (&on, at);
    view.setViewPosition (0, juce::jmax (0, juce::roundToInt (inContent.y) - view.getHeight() / 2));
    const auto from = window.getLocalPoint (&on, at);
    const auto before = view.getViewPositionY();

    const auto touch = [&window] (juce::Point<float> where, juce::ModifierKeys mods)
    {
        window.getPeer()->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, where, mods, 0.0f, 0.0f, juce::Time::currentTimeMillis());
    };
    touch (from, {});
    touch (from, juce::ModifierKeys::leftButtonModifier);

    for (int i = 1; i <= 10; ++i)
        touch (from.translated (0.0f, (before > 0 ? 3.0f : -3.0f) * (float) i), juce::ModifierKeys::leftButtonModifier);

    const auto moved = std::abs (view.getViewPositionY() - before);
    touch (from, {});
    window.removeAllChildren();
    return moved;
}

void checkSlidersKeepTheView (juce::Component& panel, size_t atLeast)
{
    auto& view = *allIn<juce::Viewport> (panel).front();
    size_t tried = 0;

    for (auto* slider : allIn<juce::Slider> (*view.getViewedComponent()))
    {
        if (! slider->isVisible() || slider->getBounds().isEmpty())
            continue;

        INFO (slider->getTitle() << " " << slider->getBounds().toString());
        CHECK (scrolledBy (panel, view, *slider, slider->getLocalBounds().toFloat().getCentre()) == 0);
        ++tried;
    }

    CHECK (tried >= atLeast);
}
}

TEST_CASE ("A knob or a fader under a finger does not scroll the panel it is on", "[finger-scroll]")
{
    juce::UndoManager undo;
    auto song = model::Song::create ("Scrolled");

    SECTION ("a text clip's settings")
    {
        auto row = song.addGenerator ("Words", model::Generator::visualTextType, nullptr);
        const auto clip = song.getPlaylist().addVisualClip (row, {}, 0.0, 4.0, nullptr);
        model::VisualLook (clip.state).setText ("Carve", nullptr);
        app::ClipPropertiesPanel panel (undo);
        panel.setSize (260, 300);
        panel.setSong (song);
        panel.setSelection ({ model::PlaylistItem (clip.state) });
        checkSlidersKeepTheView (panel, 5);

        // Nor does moving the words over the preview; beside the controls, the
        // panel scrolls as it did.
        auto& view = *allIn<juce::Viewport> (panel).front();
        auto& handle = *allIn<app::VisualPlaceHandle> (panel).front();
        CHECK (scrolledBy (panel, view, handle, handle.getThingArea().getCentre()) == 0);
        CHECK (scrolledBy (panel, view, *view.getViewedComponent(), { 3.0f, 330.0f }) > 0);
    }

    SECTION ("a pattern clip's")
    {
        auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
        const auto clip = song.getPlaylist().addClip (synth, synth.addPattern ("A", 4.0, nullptr), 0.0, nullptr);
        app::ClipPropertiesPanel panel (undo);
        panel.setSize (260, 120);
        panel.setSong (song);
        panel.setSelection ({ model::PlaylistItem (clip.state) });
        checkSlidersKeepTheView (panel, 3);
    }

    SECTION ("a track's strip")
    {
        auto synth = song.addGenerator ("Synth", model::Generator::synthType, nullptr);
        song.addReturn ("Room", nullptr);
        app::TrackPanel panel (undo);
        panel.setSize (260, 150);
        panel.setSong (song);
        panel.setGenerator (synth.getId());
        checkSlidersKeepTheView (panel, 3);
    }

    SECTION ("an SFZ's own knobs")
    {
        app::KnobFlow panel ("Controls");
        std::vector<std::pair<juce::String, std::shared_ptr<app::KnobParameter>>> knobs;

        for (int i = 0; i < 12; ++i)
            knobs.emplace_back ("Knob", std::make_shared<SomeKnob>());

        panel.setSize (220, 150);
        panel.setKnobs (knobs);
        checkSlidersKeepTheView (panel, 12);
    }
}
