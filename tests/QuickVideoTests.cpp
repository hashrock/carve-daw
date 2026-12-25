// The video made in a few choices (model::QuickVideo) and its window: rows of
// the song's own, found again by their marks, and nobody else's touched.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "MessagePump.h"
#include "ModelAssertions.h"
#include "app/AppSettings.h"
#include "app/ExportComponent.h"
#include "app/PictureFile.h"
#include "app/QuickVideoComponent.h"
#include "model/QuickVideo.h"
#include "visual/ShortVideo.h"

using namespace carve;
using namespace carve::model;

namespace
{
// The app's folder somewhere of its own, for as long as this is there.
struct OwnFolder
{
    juce::File before = app::AppSettings::getFolder();
    juce::File folder = juce::File::createTempFile ("carve-quick-video");

    OwnFolder()   { folder.createDirectory(); app::AppSettings::useFolder (folder); }
    ~OwnFolder()  { app::AppSettings::useFolder (before); folder.deleteRecursively(); }
};

struct Tune
{
    Song song = Song::create ("Quick");
    juce::UndoManager um;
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

    void put (const QuickVideo& video)
    {
        um.beginNewTransaction();
        putQuickVideo (song, video, &um);
        CHECK (carve::test::describeModelProblems (song).toStdString() == "");
    }

    juce::StringArray rows() const
    {
        juce::StringArray types;

        for (const auto& generator : song.getGenerators())
            types.add (generator.state[ids::type].toString());

        return types;
    }

    // The first clip of the first row of this type.
    VisualClip clip (const char* type) const
    {
        for (const auto& clip : song.getPlaylist().getVisualClips())
            if (song.findGenerator (clip.getGeneratorId())->state[ids::type].toString() == type)
                return clip;

        FAIL (type);
        return VisualClip ({});
    }

    juce::Image frame (const visual::VisualScene& scene, double seconds)
    {
        juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), scene, seconds, cache);
        return image;
    }

    juce::Image frame (double seconds)  { return frame (visual::VisualScene::build (song, nullptr), seconds); }
};

const VisualLook::Portrait somebody { "abc", {}, "somebody.zip", "Somebody", 1 }, another { "def", {}, "another.zip", "Another", 1 };

const juce::String roll = Generator::visualPianoRollType, character = Generator::visualPortraitType,
                   colour = Generator::visualColourType, pictures = Generator::visualSamplerType;

juce::File savePicture (const juce::File& folder, int width, int height)
{
    juce::Image image (juce::Image::RGB, width, height, true);
    juce::Graphics g (image);
    g.setGradientFill ({ juce::Colours::navy, 0.0f, 0.0f, juce::Colours::orange, (float) width, (float) height, false });
    g.fillAll();
    const auto file = folder.getChildFile ("sunset.png");
    juce::FileOutputStream out (file);
    juce::PNGImageFormat().writeImageToStream (image, out);
    return file;
}

// How far apart two pictures are at the worst of a grid of points, 0..255.
int furthestApart (const juce::Image& a, const juce::Image& b)
{
    int furthest = 0;

    for (int y = 0; y < a.getHeight(); y += 3)
        for (int x = 0; x < a.getWidth(); x += 3)
        {
            const auto p = a.getPixelAt (x, y), q = b.getPixelAt (x, y);
            furthest = juce::jmax (furthest, std::abs (p.getRed() - q.getRed()), std::abs (p.getGreen() - q.getGreen()), std::abs (p.getBlue() - q.getBlue()));
        }

    return furthest;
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
}

TEST_CASE ("A quick video is rows of the song, all put there in one step", "[quick-video][undo]")
{
    Tune t;
    const auto before = t.song.state.createCopy();
    CHECK_FALSE (readQuickVideo (t.song));

    QuickVideo video;
    video.shape = GENERATE (Song::VideoShape::portrait, Song::VideoShape::landscape);
    video.sourceId = t.singer.getId();
    video.showsLyrics = false;
    video.portrait = somebody;
    video.portraitSize = 1.3f;
    video.colour = 0xff123456;
    t.put (video);

    // Every track's row where it was, the video's from the front to the back.
    CHECK (t.rows() == juce::StringArray { Generator::synthType, Generator::utauType, roll, character, colour });
    CHECK (t.song.getVideoShape() == video.shape);
    CHECK (t.song.getLengthBeats() == 4.0);

    const auto again = Song::fromXml (t.song.toXmlString());
    REQUIRE (again);
    const auto read = readQuickVideo (*again);
    REQUIRE (read);
    CHECK (read->shape == video.shape);
    CHECK (read->sourceId == video.sourceId);
    CHECK_FALSE (read->showsLyrics);
    CHECK (read->portrait == somebody);
    CHECK (read->portraitSize == 1.3f);
    CHECK (read->colour == video.colour);

    t.um.undo();
    CHECK (t.song.state.isEquivalentTo (before));
    t.um.redo();
    CHECK (readQuickVideo (t.song));
}

TEST_CASE ("A quick video put again changes its own rows and no others", "[quick-video]")
{
    Tune t;
    QuickVideo video;
    video.sourceId = t.singer.getId();
    video.portrait = somebody;

    // The user's own, before and after.
    auto mine = t.song.addGenerator ("Mine", Generator::visualTextType, nullptr);
    t.song.getPlaylist().addVisualClip (mine, {}, 0.0, 2.0, nullptr);
    const auto minesBefore = mine.state.createCopy();
    t.put (video);
    CHECK (t.rows() == juce::StringArray { Generator::synthType, Generator::utauType, roll, character, Generator::visualTextType, colour });

    // Put right by hand: these stay, whatever is chosen after.
    VisualLook hers (t.clip (Generator::visualPortraitType).state);
    hers.setAcross (0.3f, nullptr);
    hers.setPortraitSize (0.9f, nullptr);
    VisualLook notes (t.clip (Generator::visualPianoRollType).state);
    notes.setTint (VisualLook::Tint::pink, nullptr);
    auto duplicate = t.song.duplicateGenerator (*t.song.findGenerator (t.clip (Generator::visualPianoRollType).getGeneratorId()), nullptr);
    CHECK_FALSE (outlastsSong (duplicate));
    t.song.removeGenerator (duplicate, nullptr);

    // The song grows, and so do they.
    t.song.getPlaylist().addClip (t.lead, t.lead.getPatterns().front(), 12.0, nullptr);
    video.portrait = another;
    video.sourceId = {};
    video.portraitSize = 0.4f;
    t.put (video);
    CHECK (t.rows().size() == 6);
    CHECK (hers.getPortrait() == another);
    CHECK (hers.getAcross() == 0.3f);
    CHECK (hers.getPortraitSize() == 0.9f);
    CHECK (notes.getTint() == VisualLook::Tint::pink);
    CHECK (notes.getSourceId().isEmpty());
    CHECK (mine.state.isEquivalentTo (minesBefore));

    for (const auto* type : { Generator::visualPianoRollType, Generator::visualPortraitType, Generator::visualColourType })
        CHECK (t.clip (type).getEnd() == 16.0);

    CHECK (t.clip (Generator::visualTextType).getEnd() == 2.0);

    // And shrinks: they do not keep it as long as it was.
    t.song.getPlaylist().removeClip (t.song.getPlaylist().getClips().back(), nullptr);
    t.put (video);
    CHECK (t.song.getLengthBeats() == 4.0);

    // Nobody, and the notes are back where they go by themselves.
    CHECK (notes.state.hasProperty (ids::visualPosition));
    video.portrait = {};
    t.put (video);
    CHECK_FALSE (t.rows().contains (character));
    CHECK_FALSE (notes.state.hasProperty (ids::visualPosition));

    // A picture for the colour: another kind of row in its place.
    const OwnFolder own;
    video.picture = savePicture (own.folder, 60, 40);
    t.put (video);
    CHECK_FALSE (t.rows().contains (colour));
    CHECK (t.rows().contains (pictures));
    CHECK (VisualLook (t.clip (Generator::visualSamplerType).state).getFit() == VisualLook::Fit::fill);
}

TEST_CASE ("Only a quick video's rows are still there while the reverb rings out", "[quick-video]")
{
    Tune t;
    auto mine = t.song.addGenerator ("Mine", Generator::visualColourType, nullptr);
    VisualLook (t.song.getPlaylist().addVisualClip (mine, {}, 0.0, 4.0, nullptr).state).setColour (juce::Colours::white.getARGB(), nullptr);
    const auto after = t.song.secondsFromBeats (4.0) + 0.5;
    CHECK (t.frame (after).getPixelAt (20, 20) == juce::Colours::black);

    QuickVideo video;
    video.colour = juce::Colours::teal.getARGB();
    t.put (video);
    CHECK (t.frame (0.1).getPixelAt (20, 20) == juce::Colours::white);   // the user's, in front of the background
    CHECK (t.frame (after).getPixelAt (20, 20) == juce::Colours::teal);
    CHECK (t.song.getLengthBeats() == 4.0);
}

TEST_CASE ("A quick video looks as the export dialog's short video did", "[quick-video][short-video][portrait]")
{
    const OwnFolder own;
    Tune t;
    const juce::SharedResourcePointer<app::Portraits> portraits;
    const auto file = juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile ("portrait/layers.zip");
    juce::String id;
    portraits->look (file, [&] (const std::vector<visual::PortraitSource>& sources)
    {
        portraits->add (file, sources.front(), [&id] (const juce::String& added) { id = added; }, {});
    }, {});

    for (const auto end = juce::Time::getMillisecondCounter() + 60000; portraits->isLoading() && juce::Time::getMillisecondCounter() < end;)
    {
        carve::test::deliverMessages();
        juce::Thread::sleep (2);
    }

    REQUIRE (portraits->getOpened (id) != nullptr);
    const bool withPortrait = GENERATE (true, false);

    // The frame's own size, so that scaling it twice is no difference.
    const auto picture = savePicture (own.folder, 720, 1280);

    visual::ShortVideo before;
    before.sourceId = t.singer.getId();
    before.picture = app::loadPictureUpright (picture, 4000);

    QuickVideo now;
    now.sourceId = t.singer.getId();
    now.picture = picture;

    if (withPortrait)
    {
        before.portrait = portraits->getOpened (id)->picture;
        now.portrait = portraits->find (id)->getReference();
    }

    t.put (now);

    for (const auto seconds : { 0.25, 0.75, 1.2, 2.3 })
    {
        INFO (seconds << " s, " << (withPortrait ? "with" : "without") << " a character");
        CHECK (furthestApart (t.frame (seconds), t.frame (visual::buildShortVideo (t.song, before), seconds)) <= 6);
    }
}

TEST_CASE ("The quick video window puts what it shows, and opens on it again", "[quick-video][undo]")
{
    const OwnFolder own;
    Tune t;

    {
        app::QuickVideoComponent window (t.song, t.um);
        CHECK (window.getChoices().sourceId == t.singer.getId());   // whoever sings
        CHECK (window.getChoices().shape == Song::VideoShape::portrait);
        CHECK (window.takePicture (savePicture (own.folder, 300, 200)));

        // A copy: the one picked may go.
        own.folder.getChildFile ("sunset.png").deleteFile();
        CHECK (window.getChoices().picture.existsAsFile());
        CHECK (t.rows().size() == 2);
        CHECK_FALSE (t.um.canUndo());
        window.put();
    }

    REQUIRE (readQuickVideo (t.song));
    CHECK (t.clip (Generator::visualSamplerType).getFile().existsAsFile());

    // Another song starts from the picture used last.
    Tune other;
    CHECK (app::QuickVideoComponent (other.song, other.um).getChoices().picture == readQuickVideo (t.song)->picture);

    app::QuickVideoComponent again (t.song, t.um);
    auto choices = again.getChoices();
    CHECK (choices.picture == readQuickVideo (t.song)->picture);
    choices.shape = Song::VideoShape::landscape;
    choices.picture = juce::File();
    again.setChoices (choices);
    again.put();
    CHECK (t.rows() == juce::StringArray { Generator::synthType, Generator::utauType, roll, colour });
    CHECK (t.song.getVideoShape() == Song::VideoShape::landscape);

    t.um.undo();
    CHECK (t.rows().contains (pictures));
    CHECK (t.song.getVideoShape() == Song::VideoShape::portrait);
    t.um.undo();
    CHECK (t.rows().size() == 2);
}

TEST_CASE ("The quick video window's controls keep clear of each other at any size", "[quick-video]")
{
    const OwnFolder own;
    Tune t;
    app::QuickVideoComponent window (t.song, t.um);

    for (const auto size : { juce::Point<int> (420, 640), juce::Point<int> (390, 700), juce::Point<int> (320, 480), juce::Point<int> (820, 1000) })
    {
        INFO (size.x << " by " << size.y);
        window.setSize (size.x, size.y);
        checkNothingOverlaps (window);

        for (auto* child : window.getChildren())
            if (auto* viewport = dynamic_cast<juce::Viewport*> (child))
                checkNothingOverlaps (*viewport->getViewedComponent());
    }
}
