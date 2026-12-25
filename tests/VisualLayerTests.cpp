// How video tracks stack: a frame is every visual sampler's picture drawn
// over the one below it, the playlist's top row in front, as the upper track
// is in a video editor. Rendered for real here, into an image, and read back
// pixel by pixel -- the order is only visible once something is drawn.

#include <cmath>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "ModelAssertions.h"
#include "model/VisualSampler.h"
#include "visual/VisualRenderer.h"

using namespace carve;
using namespace carve::model;

namespace
{
// A PNG the size of the video frame: `colour` inside `opaque` (in video
// pixels), clear everywhere else, written into `folder`.
juce::File writePicture (const juce::File& folder, const juce::String& name, juce::Colour colour,
                         juce::Rectangle<int> opaque)
{
    juce::Image image (juce::Image::ARGB, visual::videoWidth, visual::videoHeight, true);
    {
        juce::Graphics g (image);
        g.setColour (colour);
        g.fillRect (opaque);
    }

    auto file = folder.getChildFile (name + ".png");
    file.getParentDirectory().createDirectory();

    juce::FileOutputStream out (file);
    juce::PNGImageFormat().writeImageToStream (image, out);
    return file;
}

struct Fixture
{
    // A folder of its own. These pictures used to go into one fixed folder
    // under the system's temp directory, deleted and rewritten by every
    // fixture -- so two test runs at once (two checkouts, or ctest -j) wrote
    // over each other's squares, and now and then one drew a frame from a
    // file the other had just deleted.
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("carve-visual-layers-" + juce::Uuid().toString());

    Song song = Song::create ("Layers");
    juce::UndoManager um;
    visual::MediaCache cache;

    // Top row: a red square in the middle of a clear frame. Bottom row: blue,
    // edge to edge.
    Generator upper = song.addGenerator ("Upper", Generator::visualSamplerType, &um);
    Generator lower = song.addGenerator ("Lower", Generator::visualSamplerType, &um);

    Fixture()
    {
        song.setVideoShape (Song::VideoShape::landscape, nullptr);   // the frame the pictures are made for
        song.getPlaylist().addVisualClip (upper, writePicture (folder, "square", juce::Colours::red, { 540, 260, 200, 200 }),
                                          0.0, 4.0, &um);
        song.getPlaylist().addVisualClip (lower, writePicture (folder, "backdrop", juce::Colours::blue,
                                                               { 0, 0, visual::videoWidth, visual::videoHeight }),
                                          0.0, 4.0, &um);
    }

    ~Fixture()  { folder.deleteRecursively(); }

    juce::Image frame()
    {
        juce::Image image (juce::Image::RGB, visual::videoWidth, visual::videoHeight, true);
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), visual::VisualScene::build (song, nullptr), 0.5, cache);
        return image;
    }
};

bool isRed (juce::Colour c)   { return c.getRed() > 200 && c.getBlue() < 50; }
bool isBlue (juce::Colour c)  { return c.getBlue() > 200 && c.getRed() < 50; }
} // namespace

TEST_CASE ("The top video track is drawn in front, the ones below show through", "[visual]")
{
    Fixture f;
    const auto image = f.frame();

    // The square is on top of the backdrop...
    CHECK (isRed (image.getPixelAt (640, 360)));
    // ...and round it, where the upper picture is clear, the lower one shows.
    CHECK (isBlue (image.getPixelAt (100, 100)));
}

TEST_CASE ("Layers run back to front, bottom row first", "[visual]")
{
    Fixture f;
    const auto scene = visual::VisualScene::build (f.song, nullptr);

    REQUIRE (scene.layers.size() == 2);
    CHECK (scene.layers[0].generatorId == f.lower.getId());
    CHECK (scene.layers[1].generatorId == f.upper.getId());
}

TEST_CASE ("Moving a row up brings its pictures forward", "[visual][undo]")
{
    Fixture f;

    // The backdrop to the top row: now it covers the square entirely.
    f.um.beginNewTransaction();
    f.song.moveGenerator (f.lower, 0, &f.um);
    CHECK (isBlue (f.frame().getPixelAt (640, 360)));

    // And back.
    f.um.undo();
    CHECK (isRed (f.frame().getPixelAt (640, 360)));
}

TEST_CASE ("Rows that are not video tracks leave the stacking alone", "[visual]")
{
    Fixture f;

    // A synth and an audio row between and around them change nothing.
    auto synth = f.song.addGenerator ("Synth", Generator::synthType, &f.um);
    f.song.addGenerator ("Audio", Generator::audioType, &f.um);
    f.song.moveGenerator (synth, 1, &f.um);

    const auto scene = visual::VisualScene::build (f.song, nullptr);
    REQUIRE (scene.layers.size() == 2);
    CHECK (scene.layers[0].generatorId == f.lower.getId());
    CHECK (scene.layers[1].generatorId == f.upper.getId());
    CHECK (isRed (f.frame().getPixelAt (640, 360)));
}

TEST_CASE ("A short video is laid out upright, the pictures fitted across it", "[visual][undo]")
{
    Fixture f;

    CHECK (f.song.getVideoShape() == Song::VideoShape::landscape);
    CHECK (visual::VisualScene::build (f.song, nullptr).size == visual::VideoSize { 1280, 720 });

    f.um.beginNewTransaction();
    f.song.setVideoShape (Song::VideoShape::portrait, &f.um);

    const auto scene = visual::VisualScene::build (f.song, nullptr);
    REQUIRE (scene.size == visual::VideoSize { 720, 1280 });

    juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
    {
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), scene, 0.5, f.cache);
    }

    // The 16:9 pictures fill the width, in the middle of the height: the
    // square at the centre, the backdrop round it, black above and below.
    CHECK (isRed (image.getPixelAt (360, 640)));
    CHECK (isBlue (image.getPixelAt (20, 640)));
    CHECK (image.getPixelAt (360, 100).getBrightness() < 0.05f);
    CHECK (image.getPixelAt (360, 1180).getBrightness() < 0.05f);

    // Saved with the song, and back across when undone.
    const auto reloaded = Song::fromXml (f.song.toXmlString());
    REQUIRE (reloaded);
    CHECK (carve::test::describeModelProblems (*reloaded).toStdString() == "");
    CHECK (reloaded->getVideoShape() == Song::VideoShape::portrait);

    f.um.undo();
    CHECK (f.song.getVideoShape() == Song::VideoShape::landscape);
}

TEST_CASE ("A song's first video track makes its video upright, and an older song keeps its own", "[visual][undo]")
{
    using Shape = Song::VideoShape;
    const auto type = GENERATE (Generator::visualSamplerType, Generator::visualPianoRollType,
                                Generator::visualSpectrumType, Generator::visualTextType, Generator::visualColourType,
                                Generator::visualPortraitType);
    const auto reload = [] (const Song& song)
    {
        auto again = Song::fromXml (song.toXmlString());
        REQUIRE (again);
        CHECK (carve::test::describeModelProblems (*again).toStdString() == "");
        return *again;
    };

    Song song = Song::create ("New");
    juce::UndoManager um;
    song.addGenerator ("Bass", Generator::synthType, &um);
    CHECK (! song.state.hasProperty (ids::videoShape));

    // Upright, and written down with the track: one undo takes both.
    um.beginNewTransaction();
    song.addGenerator ("Video", type, &um);
    CHECK (song.getVideoShape() == Shape::portrait);
    CHECK (reload (song).getVideoShape() == Shape::portrait);
    um.undo();
    CHECK (! song.hasVisualGenerator());
    CHECK (! song.state.hasProperty (ids::videoShape));
    um.redo();
    CHECK (song.getVideoShape() == Shape::portrait);

    // Turned across it stays across, saved, and with another track.
    um.beginNewTransaction();
    song.setVideoShape (Shape::landscape, &um);
    song.addGenerator ("More", Generator::visualSamplerType, &um);
    CHECK (reload (song).getVideoShape() == Shape::landscape);
    um.undo();
    CHECK (song.getVideoShape() == Shape::portrait);

    // From before 16:9 was written down: a video track, and nothing said.
    song.state.removeProperty (ids::videoShape, nullptr);
    auto old = reload (song);
    CHECK (old.getVideoShape() == Shape::landscape);
    CHECK (visual::VisualScene::build (old, nullptr).size == visual::VideoSize { 1280, 720 });
    CHECK (! old.state.hasProperty (ids::videoShape));   // opening it changes nothing
    old.addGenerator ("More", type, nullptr);
    CHECK (old.getVideoShape() == Shape::landscape);
    CHECK (reload (old).getVideoShape() == Shape::landscape);
}

//==============================================================================
// Effects on the beat

namespace
{
using Motions = VisualLook::Effect;
using Interval = VisualLook::Interval;

double phaseAt (const Song& song, double beat, Interval interval = Interval::quarter)
{
    return effectRoundAt (song, beat, interval).phase;
}

bool near (double a, double b)  { return std::abs (a - b) < 1.0e-4; }

// How far an effect has gone from the picture at rest.
float strengthOf (Motions effect, const visual::Motion& m)
{
    switch (effect)
    {
        case Motions::shake:   return std::hypot (m.x, m.y);
        case Motions::zoom:    return m.scale - 1.0f;
        case Motions::flash:   return m.flash;
        case Motions::wobble:  return m.radians;
        case Motions::bounce:  return 1000.0f + m.y;   // down on the ground
        case Motions::none:
        case Motions::spin:
        case Motions::strobe:  break;
    }

    return 0.0f;
}
} // namespace

TEST_CASE ("An effect's rounds start on the song's bars and beats", "[visual][effects]")
{
    auto song = Song::create ("Rounds");

    CHECK (near (phaseAt (song, 0.0), 0.0));
    CHECK (near (phaseAt (song, 2.25), 0.25));
    CHECK (near (phaseAt (song, 7.0 - 1.0e-9), 0.0));   // a rounding short of the beat
    CHECK (near (phaseAt (song, 5.0, Interval::bar), 0.25));
    CHECK (near (phaseAt (song, 5.0, Interval::half), 0.5));
    CHECK (near (phaseAt (song, 5.25, Interval::eighth), 0.5));

    // 7/8 from bar 3, then 3/4: every bar line is a start, and the last
    // quarter of a 7/8 bar is half as long.
    song.addTimeSigChange (8.0, { 7, 8 }, nullptr);
    song.addTimeSigChange (15.0, { 3, 4 }, nullptr);

    for (const auto interval : { Interval::bar, Interval::half, Interval::quarter, Interval::eighth })
        for (const auto bar : { 0.0, 4.0, 8.0, 11.5, 15.0, 18.0 })
            CHECK (near (phaseAt (song, bar, interval), 0.0));

    CHECK (near (phaseAt (song, 11.25), 0.5));
    CHECK (near (phaseAt (song, 12.0), 0.5));
    CHECK (near (phaseAt (song, 17.5, Interval::half), 0.5));

    // None is counted twice or missed, whatever the bars.
    for (const auto interval : { Interval::bar, Interval::half, Interval::quarter, Interval::eighth })
    {
        auto last = effectRoundAt (song, 0.0, interval);
        CHECK (last.index == 0.0);

        for (int i = 1; i <= 24 * 32; ++i)
        {
            const auto round = effectRoundAt (song, i / 32.0, interval);
            CHECK (round.index == last.index + (round.phase < last.phase ? 1.0 : 0.0));
            last = round;
        }
    }
}

TEST_CASE ("An effect hits on the beat and is over by the next", "[visual][effects]")
{
    VisualLook look { juce::ValueTree (ids::VISUALCLIP) };

    for (const auto effect : { Motions::shake, Motions::zoom, Motions::flash, Motions::wobble, Motions::bounce })
        for (const float amount : { 0.0f, 0.5f, 1.0f })
        {
            INFO ("effect " << (int) effect << ", amount " << amount);
            look.setEffect (effect, nullptr);
            look.setAmount (amount, nullptr);
            const auto at = [&] (double phase, uint32_t seed) { return strengthOf (effect, visual::motionAt (look, { 3.0, phase }, seed)); };
            const auto onBeat = at (0.0, 1);

            for (int i = 1; i < 20; ++i)
                CHECK (at (i / 20.0, (uint32_t) i) < onBeat);

            // Without a jump into the next: a wobble and a bounce are back at
            // the top of theirs, the rest at rest.
            if (effect == Motions::wobble || effect == Motions::bounce)
                CHECK (std::abs (at (1.0, 7) - onBeat) < 1.0e-3f);
            else
                CHECK (std::abs (at (1.0, 7)) < 1.0e-3f);
        }

    // A strobe is on as the beat comes; once a round, or twice.
    look.setEffect (Motions::strobe, nullptr);
    look.setAmount (0.5f, nullptr);
    CHECK (! visual::motionAt (look, { 0.0, 0.0 }, 0).hidden);
    CHECK (visual::motionAt (look, { 0.0, 0.6 }, 0).hidden);
    look.setAmount (0.8f, nullptr);
    CHECK (visual::motionAt (look, { 0.0, 0.3 }, 0).hidden);
    CHECK (! visual::motionAt (look, { 0.0, 0.6 }, 0).hidden);

    // A spin is a whole number of quarter turns round on every beat, and goes
    // on from the one before.
    look.setEffect (Motions::spin, nullptr);
    for (const float amount : { 0.0f, 0.3f, 0.5f, 1.0f })
    {
        look.setAmount (amount, nullptr);
        for (int i = 0; i < 5; ++i)
        {
            const auto quarters = visual::motionAt (look, { (double) i, 0.0 }, 0).radians / juce::MathConstants<float>::halfPi;
            CHECK (std::abs (quarters - std::round (quarters)) < 1.0e-3f);
            const auto before = visual::motionAt (look, { (double) i, 1.0 }, 0).radians, after = visual::motionAt (look, { i + 1.0, 0.0 }, 0).radians;
            CHECK (std::abs (std::remainder (before - after, juce::MathConstants<float>::twoPi)) < 1.0e-3f);
        }
    }
}

TEST_CASE ("An effect is on the beat wherever its clip starts, and as the tempo changes", "[visual][effects]")
{
    Fixture f;
    f.song.setTempo (120.0, nullptr);
    f.song.addTempoChange (2.0, 90.0, nullptr);
    f.song.addTempoChange (5.0, 173.0, nullptr);

    auto clip = f.song.getPlaylist().getVisualClips().front();
    clip.setLength (16.0, nullptr);
    f.song.removeGenerator (f.lower, nullptr);
    VisualLook (clip.state).setEffect (Motions::zoom, nullptr);

    // How wide the red square is drawn, across the middle.
    const auto widthAt = [&f] (double beat)
    {
        juce::Image image (juce::Image::RGB, visual::videoWidth, visual::videoHeight, true);
        {
            juce::Graphics g (image);
            visual::renderFrame (g, image.getBounds().toFloat(), visual::VisualScene::build (f.song, nullptr),
                                 f.song.secondsFromBeats (beat), f.cache);
        }
        int width = 0;
        for (int x = 0; x < image.getWidth(); ++x)
            width += isRed (image.getPixelAt (x, 360)) ? 1 : 0;
        return width;
    };

    for (const auto start : { 0.0, 0.5, 0.83 })
    {
        INFO ("clip from beat " << start);
        clip.setStart (start, nullptr);

        for (const auto beat : { 1.0, 2.0, 3.0, 5.0, 6.0, 7.0 })
        {
            INFO ("beat " << beat);
            CHECK (std::abs (widthAt (beat) - 280) <= 2);          // 200 across, 1.4 times
            CHECK (std::abs (widthAt (beat + 0.5) - 210) <= 2);    // an eighth of the way in
            CHECK (std::abs (widthAt (beat + 0.98) - 200) <= 2);
        }
    }
}

TEST_CASE ("A picture made for a short video fills its upright frame", "[visual]")
{
    Fixture f;
    f.song.setVideoShape (Song::VideoShape::portrait, nullptr);
    const auto size = visual::getVideoSize (Song::VideoShape::portrait);
    const auto file = f.folder.getChildFile ("upright.png");
    {
        juce::Image picture (juce::Image::ARGB, size.width, size.height, true);
        picture.clear (picture.getBounds(), juce::Colours::red);
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (picture, out);
    }

    auto top = f.song.addGenerator ("Illustration", Generator::visualSamplerType, nullptr);
    f.song.moveGenerator (top, 0, nullptr);
    f.song.getPlaylist().addVisualClip (top, file, 0.0, 4.0, nullptr);

    juce::Image image (juce::Image::RGB, size.width, size.height, true);
    {
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), visual::VisualScene::build (f.song, nullptr), 0.5, f.cache);
    }

    for (const auto corner : { image.getBounds().getTopLeft(), image.getBounds().getBottomRight() - juce::Point<int> (1, 1) })
        CHECK (isRed (image.getPixelAt (corner.x, corner.y)));
}

TEST_CASE ("An upright flipbook fills a short video, and is fitted in one that is across", "[visual][upright]")
{
    Fixture f;
    visual::Flipbook book (visual::Flipbook::Shape::portrait);
    visual::Flipbook::Brush fill;
    fill.tool = visual::Flipbook::Tool::fill;
    fill.colour = 4;
    book.fill (0, 0, { 0, 0 }, fill);
    const auto colour = book.getColour (4);
    const auto file = f.folder.getChildFile ("upright.gif");
    REQUIRE (book.save (file));

    auto song = Song::create ("Upright");
    const auto row = song.addGenerator ("Video", Generator::visualSamplerType, nullptr);
    song.getPlaylist().addVisualClip (row, file, 0.0, 4.0, nullptr);

    const auto draw = [&]
    {
        const auto scene = visual::VisualScene::build (song, nullptr);
        juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), scene, 0.5, f.cache);
        return image;
    };

    const auto upright = draw();
    REQUIRE (upright.getBounds() == juce::Rectangle<int> (720, 1280));

    for (const auto& at : { juce::Point<int> (0, 0), juce::Point<int> (719, 0), juce::Point<int> (0, 1279), juce::Point<int> (719, 1279) })
        CHECK (upright.getPixelAt (at.x, at.y) == colour);

    // 405 across in the middle, all of its height.
    song.setVideoShape (Song::VideoShape::landscape, nullptr);
    const auto across = draw();
    REQUIRE (across.getBounds() == juce::Rectangle<int> (1280, 720));
    CHECK (across.getPixelAt (640, 2) == colour);
    CHECK (across.getPixelAt (640, 717) == colour);
    CHECK (across.getPixelAt (445, 360) == colour);
    CHECK (across.getPixelAt (430, 360).getBrightness() < 0.05f);
    CHECK (across.getPixelAt (850, 360).getBrightness() < 0.05f);
}

TEST_CASE ("A picture fills the frame when asked to, cut and not squashed", "[visual]")
{
    Fixture f;
    // A photo of a camera's size, red over its middle third and blue beside it.
    juce::Image photo (juce::Image::RGB, 3000, 2000, true);
    {
        juce::Graphics g (photo);
        g.fillAll (juce::Colours::blue);
        g.setColour (juce::Colours::red);
        g.fillRect (1000, 0, 1000, 2000);
    }
    const auto file = f.folder.getChildFile ("photo.png");
    {
        juce::FileOutputStream out (file);
        REQUIRE (juce::PNGImageFormat().writeImageToStream (photo, out));
    }

    auto song = Song::create ("Fill");
    const auto row = song.addGenerator ("Video", Generator::visualSamplerType, nullptr);
    VisualLook look (song.getPlaylist().addVisualClip (row, file, 0.0, 4.0, nullptr).state);

    const auto draw = [&]
    {
        const auto scene = visual::VisualScene::build (song, nullptr);
        juce::Image image (juce::Image::RGB, scene.size.width, scene.size.height, true);
        juce::Graphics g (image);
        visual::renderFrame (g, image.getBounds().toFloat(), scene, 0.5, f.cache);
        return image;
    };

    // Whole, as it always was: bars over and under.
    CHECK (look.getFit() == VisualLook::Fit::whole);
    CHECK (draw().getPixelAt (360, 5).getBrightness() < 0.05f);

    // 1920 x 1280 with the middle 720 seen, 640 of them red.
    look.setFit (VisualLook::Fit::fill, nullptr);
    const auto upright = draw();
    CHECK (upright.getPixelAt (360, 5).getRed() > 200);
    CHECK (upright.getPixelAt (360, 1275).getRed() > 200);
    CHECK (upright.getPixelAt (50, 640).getRed() > 200);
    CHECK (upright.getPixelAt (15, 640).getBlue() > 200);

    // Not blown up from the size it is seen whole at.
    CHECK (f.cache.get (file, visual::MediaCache::Room::cover)->frames.front().getHeight() == 1280);
    CHECK (f.cache.get (file)->frames.front().getWidth() == 1280);

    song.setVideoShape (Song::VideoShape::landscape, nullptr);
    const auto across = draw();
    CHECK (across.getPixelAt (5, 5).getBlue() > 200);
    CHECK (across.getPixelAt (640, 5).getRed() > 200);

    look.setFit (VisualLook::Fit::whole, nullptr);
    CHECK_FALSE (look.state.hasProperty (ids::visualFit));
}
