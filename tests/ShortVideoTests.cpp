// The short video made from the song alone (visual::buildShortVideo) and its
// choices in the export dialog: the notes of one track over one picture,
// upright, with nothing added to the song.

#include <catch2/catch_test_macros.hpp>

#include "MessagePump.h"
#include "app/ExportComponent.h"
#include "app/PictureFile.h"
#include "app/AppSettings.h"
#include "app/PortraitSettings.h"
#include "app/ShortPortrait.h"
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

// The app's folder somewhere of its own, for as long as this is there.
struct OwnFolder
{
    juce::File before = app::AppSettings::getFolder();
    juce::File folder = juce::File::createTempFile ("carve-portraits");

    OwnFolder()   { folder.createDirectory(); app::AppSettings::useFolder (folder); }
    ~OwnFolder()  { app::AppSettings::useFolder (before); folder.deleteRecursively(); }
};

juce::File seed (const char* name)   { return juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile (name); }

void wait (const app::ShortPortrait& portrait)
{
    for (const auto end = juce::Time::getMillisecondCounter() + 60000; portrait.isLoading() && juce::Time::getMillisecondCounter() < end;)
    {
        carve::test::deliverMessages();
        juce::Thread::sleep (2);
    }

    REQUIRE (! portrait.isLoading());
}

void addPortrait (app::ShortPortrait& portrait, const juce::File& file)
{
    portrait.look (file, [&portrait, file] (std::vector<visual::PortraitSource> sources) { portrait.add (file, sources.front(), {}); });
    wait (portrait);
}

void checkNothingOverlaps (const juce::Component& page)
{
    juce::Array<juce::Component*> shown;

    for (auto* child : page.getChildren())
        if (child->isVisible() && ! child->getBounds().isEmpty())
            shown.add (child);

    for (auto* child : shown)
    {
        INFO (child->getBounds().toString().toStdString());
        CHECK (page.getLocalBounds().contains (child->getBounds()));

        for (auto* other : shown)
            CHECK ((other == child || ! other->getBounds().intersects (child->getBounds())));
    }
}

void saveShot (juce::Component& page, const juce::String& name)
{
    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("CARVE_EDITOR_SHOTS", {}); folder.isNotEmpty())
    {
        const juce::File shots (folder);
        shots.createDirectory();
        const auto file = shots.getChildFile (name + ".png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (page.createComponentSnapshot (page.getLocalBounds(), true, 2.0f), out);
    }
}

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

TEST_CASE ("A character is kept as it was left, in a copy of its own", "[short-video][portrait]")
{
    const OwnFolder own;
    const juce::TemporaryFile lent (".zip");
    REQUIRE (seed ("portrait/layers.zip").copyFileTo (lent.getFile()));
    visual::PortraitLook wanted;
    juce::String id;

    {
        app::ShortPortrait portrait;
        portrait.openLast();
        CHECK (portrait.getAll().empty());

        addPortrait (portrait, lent.getFile());
        REQUIRE (portrait.getChosen() != nullptr);
        CHECK (portrait.getChosen()->look.hasMouth());
        CHECK (portrait.getChosen()->credit == portrait.getChosen()->name);
        REQUIRE (portrait.getPicture() != nullptr);

        // Put right by hand: a sung like i, and no blinking.
        id = portrait.getChosen()->id;
        wanted = portrait.getChosen()->look;
        wanted.mouths[0] = wanted.mouths[1];
        wanted.eyesClosed = -1;
        const auto before = portrait.getPicture();
        portrait.setLook (wanted);
        wait (portrait);
        CHECK (portrait.getPicture() != before);

        portrait.setPlace (1.2f, 0.25f);
        portrait.setCredit ("Somebody");

        // The same file again is the same character, not another.
        addPortrait (portrait, lent.getFile());
        CHECK (portrait.getAll().size() == 1);
    }

    // The next time, with the file it came in gone.
    lent.getFile().deleteFile();
    app::ShortPortrait portrait;
    juce::StringArray problems;
    portrait.onProblem = [&problems] (const juce::String& words) { problems.add (words); };
    portrait.openLast();
    wait (portrait);

    REQUIRE (portrait.getChosen() != nullptr);
    CHECK (portrait.getChosen()->id == id);
    CHECK (portrait.getChosen()->look == wanted);
    CHECK (portrait.getChosen()->size == 1.2f);
    CHECK (portrait.getChosen()->position == 0.25f);
    CHECK (portrait.getChosen()->credit == "Somebody");
    CHECK (portrait.getPicture() != nullptr);
    CHECK (problems.isEmpty());

    portrait.remove (id);
    wait (portrait);
    CHECK (portrait.getAll().empty());
    CHECK (portrait.getChosen() == nullptr);
    CHECK (app::ShortPortrait::getFolder().getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
}

TEST_CASE ("A file with no character in it is said to have none, and nothing is kept", "[short-video][portrait]")
{
    const OwnFolder own;
    app::ShortPortrait portrait;
    juce::StringArray problems;
    portrait.onProblem = [&problems] (const juce::String& words) { problems.add (words); };

    const juce::TemporaryFile other (".zip");
    other.getFile().replaceWithText ("not a zip");
    portrait.look (other.getFile(), [] (auto) { FAIL ("nothing was in it"); });
    wait (portrait);
    CHECK (problems.size() == 1);

    // Found by its name, and then not to be read.
    const juce::TemporaryFile broken (".psd");
    broken.getFile().replaceWithText ("not a drawing");
    portrait.add (broken.getFile(), {}, [] { FAIL ("it cannot be read"); });
    wait (portrait);
    CHECK (problems.size() == 2);
    CHECK (portrait.getChosen() == nullptr);
    CHECK (app::ShortPortrait::getFolder().getNumberOfChildFiles (juce::File::findFilesAndDirectories) == 0);
}

TEST_CASE ("The export dialog's character is in the video, and its page fits a phone", "[short-video][portrait]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    const OwnFolder own;
    Tune tune;

    for (const auto size : { juce::Point<int> (400, 0), juce::Point<int> (390, 640), juce::Point<int> (320, 480), juce::Point<int> (820, 1000) })
    {
        app::ExportComponent dialog (tune.song, false);
        dialog.chooseShortVideo();
        addPortrait (dialog.getShortPortrait(), seed ("portrait/layers.zip"));

        if (size.y > 0)
            dialog.setSize (size.x, size.y);

        INFO (size.x << " wide");
        dialog.showPortraitSettings (true);
        const auto* page = dynamic_cast<app::PortraitSettings*> (dialog.getChildren().getLast());
        REQUIRE (page != nullptr);
        CHECK (page->getBounds() == dialog.getLocalBounds());
        checkNothingOverlaps (*page);
    }
}

TEST_CASE ("Any layer can be chosen for a face, and the readme read", "[short-video][portrait]")
{
    const OwnFolder own;

    for (const auto* name : { "portrait/layers.zip", "portrait/pictures.zip" })
    {
        INFO (name);
        app::ShortPortrait portrait;
        addPortrait (portrait, seed (name));
        REQUIRE (portrait.getDrawing() != nullptr);
        app::PortraitSettings page (portrait.getChosenId());
        page.setSize (390, 640);

        const auto& parts = portrait.getDrawing()->getParts();
        const auto& look = portrait.getChosen()->look;
        const bool inLayers = portrait.getChosen()->source.kind == visual::PortraitSource::Kind::layers;

        for (int face = 0; face < 8; ++face)
        {
            const auto menu = page.buildLayerMenu (face);
            const auto current = face < 6 ? look.mouths[(size_t) face] : face == 6 ? look.eyesOpen : look.eyesClosed;
            std::set<int> offered;

            for (juce::PopupMenu::MenuItemIterator items (menu, true); items.next();)
            {
                const auto& item = items.getItem();

                if (item.itemID <= 0 || item.subMenu != nullptr)
                    continue;

                const auto part = item.itemID - app::PortraitSettings::firstLayerId;
                CHECK (part < (int) parts.size());
                CHECK (item.isTicked == (part == current));
                offered.insert (part);
            }

            CHECK (offered.count (-1) == 1);

            if (inLayers)
                CHECK (offered.size() == parts.size() + 1);
            else
                CHECK (offered.size() > 1);
        }

        for (auto* child : page.getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*> (child); button != nullptr && button->getButtonText() == TRANS ("Readme and Terms..."))
            {
                REQUIRE (button->isEnabled());

                if (portrait.getPortraits().getOpened (portrait.getChosenId())->notes.size() == 1)
                {
                    const auto before = page.getNumChildComponents();
                    button->onClick();
                    REQUIRE (page.getNumChildComponents() == before + 1);
                    checkNothingOverlaps (*page.getChildren().getLast());
                    saveShot (page, "portrait-readme");
                }

                break;
            }
    }
}

TEST_CASE ("The export dialog's short video fits a phone", "[short-video]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    const OwnFolder own;
    Tune tune;

    for (const auto size : { juce::Point<int> (400, 0), juce::Point<int> (390, 640), juce::Point<int> (320, 480) })
    {
        app::ExportComponent dialog (tune.song, false);
        dialog.chooseShortVideo();

        if (size.y > 0)
            dialog.setSize (size.x, size.y);

        INFO (size.x << " wide");
        checkNothingOverlaps (dialog);

        saveShot (dialog, "short-video-" + juce::String (dialog.getWidth()));
    }
}

TEST_CASE ("A song with no Video track is exported as a short video", "[short-video]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    const OwnFolder own;
    Tune tune;
    const juce::TemporaryFile file (app::getVideoFormat()->extension);
    app::ExportComponent dialog (tune.song, false);
    dialog.chooseShortVideo();

    // With a character in it; a real one, to look at, by its path.
    const auto given = juce::SystemStats::getEnvironmentVariable ("CARVE_PORTRAIT_FILE", {});
    addPortrait (dialog.getShortPortrait(), given.isNotEmpty() ? juce::File (given) : seed ("portrait/layers.zip"));
    REQUIRE (dialog.getShortPortrait().getPicture() != nullptr);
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
    checkNothingOverlaps (dialog);
    saveShot (dialog, "short-video-written");

    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("CARVE_EDITOR_SHOTS", {}); folder.isNotEmpty())
        file.getFile().copyFileTo (juce::File (folder).getChildFile ("short.mp4"));
}
