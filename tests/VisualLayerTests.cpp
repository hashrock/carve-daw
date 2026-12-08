// How video tracks stack: a frame is every visual sampler's picture drawn
// over the one below it, the playlist's top row in front, as the upper track
// is in a video editor. Rendered for real here, into an image, and read back
// pixel by pixel -- the order is only visible once something is drawn.

#include <catch2/catch_test_macros.hpp>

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

    // Every song before the choice existed is across, and stays so.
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

    // Saved with the song, and back across without a trace when undone.
    const auto reloaded = Song::fromXml (f.song.toXmlString());
    REQUIRE (reloaded);
    CHECK (carve::test::describeModelProblems (*reloaded).toStdString() == "");
    CHECK (reloaded->getVideoShape() == Song::VideoShape::portrait);

    f.um.undo();
    CHECK (f.song.getVideoShape() == Song::VideoShape::landscape);
    CHECK (! f.song.state.hasProperty (ids::videoShape));
}
