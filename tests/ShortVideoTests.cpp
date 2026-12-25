// The short video made from the song alone (visual::buildShortVideo) and its
// choices in the export dialog: the notes of one track over one picture,
// upright, with nothing added to the song.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "app/ExportComponent.h"
#include "app/PictureFile.h"
#include "model/VisualNotes.h"
#include "visual/ShortVideo.h"

using namespace carve;
using namespace carve::model;

namespace
{
struct Tune
{
    Song song = Song::create ("Short");
    Generator lead = song.addGenerator ("Lead", Generator::synthType, nullptr);
    Generator singer = song.addGenerator ("Singer", Generator::utauType, nullptr);
    visual::MediaCache cache;

    Tune()
    {
        for (const auto& [generator, pitch] : { std::pair { lead, 60 }, std::pair { singer, 72 } })
        {
            auto pattern = Generator (generator).addPattern ("A", 4.0, nullptr);
            pattern.addNote (0.0, 1.0, pitch, 100, nullptr).setLyric (juce::String::fromUTF8 ("ら"), nullptr);
            pattern.addNote (2.0, 1.0, pitch + 4, 100, nullptr);
            song.getPlaylist().addClip (generator, pattern, 0.0, nullptr);
        }
    }

    juce::Image frame (const visual::ShortVideo& video, double seconds)
    {
        const auto scene = visual::buildShortVideo (song, video);
        juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), scene, seconds, cache);
        return image;
    }
};

juce::Image halves (int width, int height, juce::Colour first, juce::Colour second, bool across)
{
    juce::Image image (juce::Image::RGB, width, height, true);
    juce::Graphics g (image);
    g.fillAll (second);
    g.setColour (first);
    g.fillRect (across ? juce::Rectangle<int> (width / 2, height) : juce::Rectangle<int> (width, height / 2));
    return image;
}
}

TEST_CASE ("A short video is upright and leaves the song as it was", "[short-video]")
{
    Tune tune;
    const auto before = tune.song.state.createCopy();
    const auto scene = visual::buildShortVideo (tune.song, {});

    CHECK (scene.size.width == 720);
    CHECK (scene.size.height == 1280);
    CHECK (scene.layers.size() == 1);
    CHECK (tune.song.state.isEquivalentTo (before));
    CHECK (tune.song.getPlaylist().getVisualClips().empty());
}

TEST_CASE ("A short video's picture fills the frame, cut and not squashed", "[short-video]")
{
    Tune tune;

    // Four times as wide as high: only its middle is seen, half and half.
    const auto image = tune.frame ({ .sourceId = {}, .picture = halves (1600, 400, juce::Colours::red, juce::Colours::blue, true) }, 0.0);

    for (const int y : { 4, 1275 })
    {
        CHECK (image.getPixelAt (4, y).getRed() > 200);
        CHECK (image.getPixelAt (715, y).getBlue() > 200);
    }
}

TEST_CASE ("A short video shows the one track chosen, and leaves out the song's own pictures", "[short-video]")
{
    Tune tune;
    auto text = tune.song.addGenerator ("Words", Generator::visualTextType, nullptr);
    tune.song.getPlaylist().addVisualClip (text, {}, 0.0, 8.0, nullptr);

    const auto parts = visual::getShortVideoParts (tune.song);
    REQUIRE (parts.size() == 2);
    CHECK (visual::getDefaultShortVideoSource (parts) == tune.singer.getId());

    const auto scene = visual::buildShortVideo (tune.song, { .sourceId = tune.lead.getId(), .picture = {} });
    CHECK (scene.layers.size() == 1);
    CHECK (scene.layers.front().hits.front().look.getSourceId() == tune.lead.getId());
    CHECK (visual::getShortVideoPreviewTime (scene, 0.0) == tune.song.secondsFromBeats (0.5));

    const auto seconds = tune.song.secondsFromBeats (0.5);
    const auto size = juce::Rectangle<int> (720, 1280);
    const auto differs = [size] (const juce::Image& a, const juce::Image& b)
    {
        for (int y = 0; y < size.getHeight(); y += 4)
            for (int x = 0; x < size.getWidth(); x += 4)
                if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                    return true;

        return false;
    };

    CHECK (differs (tune.frame ({ tune.lead.getId(), {} }, seconds), tune.frame ({ tune.singer.getId(), {} }, seconds)));
}

#if JUCE_MAC
TEST_CASE ("A photo is read the way up it was taken", "[short-video]")
{
    // A JPEG 40 wide and 20 high, its left half red, noted as taken with the
    // camera turned (EXIF orientation 6: turn it clockwise to look at it).
    juce::MemoryOutputStream jpeg;
    juce::JPEGImageFormat().writeImageToStream (halves (40, 20, juce::Colours::red, juce::Colours::blue, true), jpeg);

    const juce::uint8 exif[] { 0xff, 0xe1, 0x00, 0x22, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 0x2a, 0, 0, 0, 8,
                               0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, 6, 0, 0, 0, 0, 0, 0 };
    juce::TemporaryFile file (".jpg");
    {
        juce::FileOutputStream out (file.getFile());
        const auto* bytes = static_cast<const char*> (jpeg.getData());
        out.write (bytes, 2);
        out.write (exif, sizeof (exif));
        out.write (bytes + 2, jpeg.getDataSize() - 2);
    }

    const auto image = app::loadPictureUpright (file.getFile(), 1000);
    REQUIRE (image.isValid());
    CHECK (image.getWidth() == 20);
    CHECK (image.getHeight() == 40);
    CHECK (image.getPixelAt (10, 4).getRed() > 180);
    CHECK (image.getPixelAt (10, 36).getBlue() > 180);

    CHECK (app::loadPictureUpright (file.getFile(), 20).getHeight() == 20);
}
#endif

TEST_CASE ("The export dialog's short video fits a phone", "[short-video]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    Tune tune;

    for (const auto size : { juce::Point<int> (400, 0), juce::Point<int> (390, 640), juce::Point<int> (320, 480) })
    {
        app::ExportComponent dialog (tune.song, false);
        dialog.chooseShortVideo();

        if (size.y > 0)
            dialog.setSize (size.x, size.y);

        INFO (size.x << " wide");
        juce::Array<juce::Component*> shown;

        for (auto* child : dialog.getChildren())
            if (child->isVisible() && ! child->getBounds().isEmpty())
                shown.add (child);

        for (auto* child : shown)
        {
            INFO (child->getBounds().toString().toStdString());
            CHECK (dialog.getLocalBounds().contains (child->getBounds()));

            for (auto* other : shown)
                CHECK ((other == child || ! other->getBounds().intersects (child->getBounds())));
        }

        if (const auto folder = juce::SystemStats::getEnvironmentVariable ("CARVE_EDITOR_SHOTS", {}); folder.isNotEmpty())
        {
            const juce::File shots (folder);
            shots.createDirectory();
            const auto file = shots.getChildFile ("short-video-" + juce::String (dialog.getWidth()) + ".png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            juce::PNGImageFormat().writeImageToStream (dialog.createComponentSnapshot (dialog.getLocalBounds(), true, 2.0f), out);
        }
    }
}

TEST_CASE ("A song with no Video track is exported as a short video", "[short-video]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    Tune tune;
    const juce::TemporaryFile file (app::getVideoFormat()->extension);
    app::ExportComponent dialog (tune.song, false);
    dialog.chooseShortVideo();
    dialog.renderTo (file.getFile());
    REQUIRE (dialog.isRendering());

    // Long enough for a slow machine; three seconds of video take about one.
    for (const auto end = juce::Time::getMillisecondCounter() + 120000; dialog.isRendering() && juce::Time::getMillisecondCounter() < end;)
    {
        carve::test::deliverMessages();
        juce::Thread::sleep (5);
    }

    CHECK (! dialog.isRendering());
    CHECK (file.getFile().getSize() > 10000);

    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("CARVE_EDITOR_SHOTS", {}); folder.isNotEmpty())
        file.getFile().copyFileTo (juce::File (folder).getChildFile ("short.mp4"));
}
