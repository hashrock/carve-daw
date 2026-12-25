// A character on a clip of its own: the song names it, the app has it, and one
// that is not on this device is asked for and found again.

#include <algorithm>

#include <catch2/catch_test_macros.hpp>
#include <juce_cryptography/juce_cryptography.h>

#include "PortraitDevice.h"
#include "app/MissingMediaWindow.h"
#include "app/VisualClipPanel.h"
#include "model/SongBundle.h"
#include "visual/PortraitShelf.h"
#include "visual/VisualRenderer.h"

using namespace carve;
using namespace carve::model;
using namespace carve::test;

namespace
{
struct Sung
{
    Song song = Song::create ("Sung");
    Generator singer = song.addGenerator ("Singer", Generator::utauType, nullptr);
    Generator row = song.addGenerator ("Character", Generator::visualPortraitType, nullptr);
    VisualLook look { song.getPlaylist().addVisualClip (row, {}, 0.0, 8.0, nullptr).state };

    Sung()
    {
        auto pattern = singer.addPattern ("A", 4.0, nullptr);
        pattern.addNote (0.0, 1.0, 60, 100, nullptr).setLyric (juce::String::fromUTF8 ("あ"), nullptr);
        song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);
    }

    juce::Image frame (double beat) const
    {
        const auto scene = visual::VisualScene::build (song, nullptr);
        juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
        juce::Graphics g (image);
        visual::MediaCache cache;
        visual::renderFrame (g, image.getBounds().toFloat(), scene, song.secondsFromBeats (beat), cache);
        return image;
    }
};

// Where anything was drawn on the black.
juce::Rectangle<int> drawnIn (const juce::Image& image)
{
    juce::Rectangle<int> drawn;

    for (int y = 0; y < image.getHeight(); y += 4)
        for (int x = 0; x < image.getWidth(); x += 4)
            if (image.getPixelAt (x, y).getPerceivedBrightness() > 0.05f)
                drawn = drawn.isEmpty() ? juce::Rectangle<int> (x, y, 4, 4) : drawn.getUnion ({ x, y, 4, 4 });

    return drawn;
}

bool isSame (const juce::Image& a, const juce::Image& b)
{
    for (int y = 0; y < a.getHeight(); y += 2)
        for (int x = 0; x < a.getWidth(); x += 2)
            if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                return false;

    return true;
}
}

TEST_CASE ("A clip names its character, and only that is saved and undone", "[portrait][portrait-clip]")
{
    Sung s;
    juce::UndoManager um;
    const VisualLook::Portrait wanted { "abc", "in/side.psd", "somebody.zip", "Somebody", 123 };
    CHECK (s.look.getPortrait().isEmpty());

    um.beginNewTransaction();
    s.look.setPortrait (wanted, &um);
    s.look.setPortraitSize (1.6f, &um);
    s.look.setAcross (0.2f, &um);
    s.look.setDown (0.3f, &um);
    CHECK (s.look.getPortrait() == wanted);

    const auto again = Song::fromXml (s.song.toXmlString());
    REQUIRE (again);
    const VisualLook reloaded (again->getPlaylist().getVisualClips().front().state);
    CHECK (reloaded.getPortrait() == wanted);
    CHECK (reloaded.getPortraitSize() == 1.6f);
    CHECK (reloaded.getAcross() == 0.2f);
    CHECK (reloaded.getDown() == 0.3f);

    um.beginNewTransaction();
    s.look.setPortrait ({}, &um);
    CHECK (s.look.getPortrait().isEmpty());
    um.undo();
    CHECK (s.look.getPortrait() == wanted);
    um.undo();
    CHECK (s.look.getPortrait().isEmpty());
    CHECK (s.look.getPortraitSize() == VisualLook::defaultPortraitSize);
}

TEST_CASE ("A character on a clip is drawn where it was put, singing", "[portrait][portrait-clip]")
{
    Device device;
    Sung s;
    CHECK (drawnIn (s.frame (0.5)).isEmpty());

    const auto kept = device.add (portraitSeed ("layers.zip"));
    const auto reference = kept.getReference();
    s.look.setPortrait (reference, nullptr);
    s.look.setPortraitSize (0.5f, nullptr);
    const auto standing = drawnIn (s.frame (0.5));
    REQUIRE (! standing.isEmpty());
    CHECK (std::abs (standing.getCentreX() - 360) < 12);
    CHECK (standing.getBottom() >= 1276);
    CHECK (standing.getY() >= 636);

    // Its mouth: open on the first beat, shut after it. Blinks are later.
    CHECK_FALSE (isSame (s.frame (0.5), s.frame (1.5)));
    CHECK (isSame (s.frame (1.25), s.frame (1.5)));

    s.look.setAcross (0.4f, nullptr);
    CHECK (std::abs (drawnIn (s.frame (0.5)).getCentreX() - 288) < 12);

    s.look.setDown (0.4f, nullptr);
    CHECK (std::abs (drawnIn (s.frame (0.5)).getY() - (standing.getY() - 128)) <= 4);
    s.look.setDown (0.5f, nullptr);
    CHECK_FALSE (s.look.state.hasProperty (ids::visualPosition));

    // Not a later look of the picture: what the app has now.
    CHECK (device.portraits().getCredits (s.song) == juce::StringArray { kept.credit });
    device.portraits().letGoOfAllBut (Song::create ("Another"));
    CHECK (drawnIn (s.frame (0.5)).isEmpty());
    device.portraits().wantAllOf (s.song);
    CHECK (device.portraits().isReading (s.song));
    device.wait();
    CHECK_FALSE (device.portraits().isReading (s.song));
    CHECK_FALSE (drawnIn (s.frame (0.5)).isEmpty());

    device.portraits().remove (kept.id);
    device.wait();
    CHECK (drawnIn (s.frame (0.5)).isEmpty());
    CHECK (s.look.getPortrait() == reference);
}

TEST_CASE ("A character is dragged over the preview, and goes there in the next song", "[portrait][portrait-clip]")
{
    Device device;
    Sung s;
    const auto kept = device.add (portraitSeed ("layers.zip"));
    s.look.setPortrait (kept.getReference(), nullptr);
    visual::MediaCache cache;
    app::VisualClipPanel panel (cache);
    panel.onEdit = [&s] (app::VisualClipPanel::Edit edit, bool) { edit (s.look, nullptr); };
    panel.setSize (260, 900);
    panel.setLook (s.look, VisualContent::portrait, s.song, { 0.0, 8.0 });

    app::VisualPlaceHandle* handle = nullptr;

    for (auto* child : panel.getChildren())
        if (auto* found = dynamic_cast<app::VisualPlaceHandle*> (child))
            handle = found;

    REQUIRE (handle != nullptr);
    REQUIRE (! handle->getThingArea().isEmpty());

    const auto event = [handle] (juce::Point<float> at, juce::Point<float> from)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f,
                                 0.0f, 0.0f, 0.0f, handle, handle, now, from, now, 1, at != from);
    };
    const auto from = handle->getThingArea().getCentre();
    const auto to = from + juce::Point<float> (-30.0f, -40.0f);
    handle->mouseDown (event (from, from));
    handle->mouseDrag (event (to, from));
    handle->mouseUp (event (to, from));

    CHECK (handle->getThingArea().getCentre().getDistanceFrom (to) < 0.5f);
    CHECK (s.look.getAcross() < 0.45f);
    CHECK (s.look.getDown() < 0.45f);
    const auto* now = device.portraits().find (kept.id);
    REQUIRE (now != nullptr);
    CHECK (now->position == s.look.getAcross());
    CHECK (now->down == s.look.getDown());
}

TEST_CASE ("A character is found again on another device by its contents, or by its name", "[portrait][portrait-clip]")
{
    Sung s;
    juce::String hash;

    {
        Device first;
        s.look.setPortrait (first.add (portraitSeed ("layers.zip")).getReference(), nullptr);
        s.look.setPortraitSize (0.9f, nullptr);
        hash = s.look.getPortrait().hash;
        CHECK (hash == juce::SHA256 (portraitSeed ("layers.zip")).toHexString());
    }

    Device second;
    TempFolder downloads;
    REQUIRE (second.portraits().findMissing (s.song).size() == 1);

    bool done = false;
    const auto search = [&] (bool onlyTheSame)
    {
        done = false;
        second.portraits().findInFolder (s.song, downloads.dir, onlyTheSame, [&done] { done = true; });
        second.wait();
        CHECK (done);
    };

    SECTION ("The same file under another name, without being asked for")
    {
        REQUIRE (portraitSeed ("layers.zip").copyFileTo (downloads.dir.getChildFile ("deeper").getChildFile ("x.zip")) == false);
        downloads.dir.getChildFile ("deeper").createDirectory();
        REQUIRE (portraitSeed ("layers.zip").copyFileTo (downloads.dir.getChildFile ("deeper").getChildFile ("renamed.zip")));
        search (true);
        CHECK (second.portraits().findMissing (s.song).empty());
        CHECK (s.look.getPortrait().hash == hash);
        CHECK (s.look.getPortraitSize() == 0.9f);
        CHECK_FALSE (drawnIn (s.frame (0.5)).isEmpty());
    }

    SECTION ("Another file of its name, only when it is looked for")
    {
        REQUIRE (portraitSeed ("pictures.zip").copyFileTo (downloads.dir.getChildFile ("layers.zip")));
        search (true);
        CHECK (second.portraits().findMissing (s.song).size() == 1);
        CHECK (s.look.getPortrait().hash == hash);

        search (false);
        CHECK (second.portraits().findMissing (s.song).empty());
        CHECK (s.look.getPortrait().hash != hash);
        CHECK (s.look.getPortraitSize() == 0.9f);
    }

    SECTION ("The window of missing files lists it, and closes once it is there")
    {
        int closed = 0;
        app::MissingMediaComponent window (s.song, [&closed] { ++closed; });
        CHECK (closed == 0);
        REQUIRE (portraitSeed ("layers.zip").copyFileTo (downloads.dir.getChildFile ("layers.zip")));
        search (false);
        CHECK (closed > 0);
    }
}

TEST_CASE ("A character kept before songs named them is one they can name", "[portrait][portrait-clip]")
{
    TempFolder folder;
    const auto before = app::AppSettings::getFolder();
    app::AppSettings::useFolder (folder.dir);
    const auto kept = app::Portraits::getFolder().getChildFile ("old");
    kept.createDirectory();
    REQUIRE (portraitSeed ("layers.zip").copyFileTo (kept.getChildFile ("portrait.zip")));
    kept.getChildFile ("portrait.json").replaceWithText (R"({"file":"portrait.zip","kind":"layers","path":"","name":"Old","credit":"Old","look":[],"size":1.2,"position":0.5})");

    for (int time = 0; time < 2; ++time)
    {
        const juce::SharedResourcePointer<app::Portraits> portraits;
        REQUIRE (portraits->getAll().size() == 1);
        CHECK (portraits->getAll().front().hash == juce::SHA256 (portraitSeed ("layers.zip")).toHexString());
        CHECK (portraits->getAll().front().fileName == "Old.zip");
    }

    app::AppSettings::useFolder (before);
}

TEST_CASE ("A song handed on with its files says which characters it leaves out", "[portrait][portrait-clip][bundle]")
{
    Sung s;
    CHECK (planSongBundle (s.song).portraits.isEmpty());
    s.look.setPortrait ({ "abc", {}, "somebody.zip", "Somebody", 1 }, nullptr);
    const auto bundle = planSongBundle (s.song);
    CHECK (bundle.portraits == juce::StringArray { "Somebody (somebody.zip)" });
    CHECK (bundle.files.empty());
    CHECK (bundle.missing.isEmpty());
}
