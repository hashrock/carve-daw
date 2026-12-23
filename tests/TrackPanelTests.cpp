// The selected track's strip beside the playlist, and what the playlist's row
// names do for it: their meters, and a click that lets go of the clips.

#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "app/ChosenFile.h"
#include "app/ClipPropertiesPanel.h"
#include "app/FaderTaper.h"
#include "app/LongPress.h"
#include "app/PlaylistComponent.h"
#include "app/PlaylistEmptyHint.h"
#include "app/TrackPanel.h"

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

void pump()  { juce::MessageManager::getInstance()->runDispatchLoopUntil (30); }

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
        playlist.setTool (PlaylistComponent::Tool::select);
        playlist.onClipSelectionChanged = [this] (const std::vector<model::PlaylistItem>& items) { selected = (int) items.size(); };
        playlist.onSelectGenerator = [this] (const juce::String& id) { chosen = id; playlist.setSelection (id, {}); };
        viewport.setViewedComponent (&playlist, false);
        viewport.setSize (900, 400);
        playlist.hostViewportResized();
    }

    ~Playlist()  { viewport.setViewedComponent (nullptr, false); }

    static constexpr int firstRow = app::toolStrip::height + 40;

    juce::UndoManager undo;
    model::Song song = model::Song::create ("Test");
    PlaylistComponent playlist { undo };
    juce::Viewport viewport;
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

TEST_CASE ("A click on a row's name chooses the track and lets go of the clips", "[track-panel]")
{
    Playlist p (3);
    const auto onFirstClip = juce::Point<float> (140.0f, (float) p.firstRow + 22.0f);
    const auto onSecondName = juce::Point<float> (60.0f, (float) p.firstRow + 44.0f + 12.0f);
    const auto onSecondMute = juce::Point<float> (16.0f, (float) p.firstRow + 44.0f + 33.0f);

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
    clickOn (p.playlist, { 140.0f, (float) p.firstRow + 22.0f });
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
    clickOn (p.playlist, { 140.0f, (float) p.firstRow + 22.0f });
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

TEST_CASE ("An empty song offers a UST to begin with, at any size", "[empty-hint]")
{
    app::PlaylistEmptyHint hint;
    int ust = 0;
    hint.onOpenUst = [&ust] { ++ust; };

    for (const auto [width, height] : { std::pair { 1000, 400 }, { 1000, 160 }, { 420, 300 } })
    {
        hint.setSize (width, height);
        hint.setState (app::PlaylistEmptyHint::State::noGenerators);
        const auto buttons = allIn<juce::TextButton> (hint);
        REQUIRE (buttons.size() == 3);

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

juce::Point<float> knobOf (int row)  { return { 82.0f, (float) (Playlist::firstRow + row * 44) + 33.0f }; }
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
