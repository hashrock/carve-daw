// What a video draws from the song itself over the pictures: a piano roll,
// a spectrum, text. The notes are read off the song as the engine plays them,
// and each is drawn on nothing, so the picture under it is still there.

#include <algorithm>
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "TestDictionary.h"
#include "model/VisualNotes.h"
#include "model/VisualSampler.h"
#include "visual/SongOverlays.h"
#include "visual/TextFonts.h"
#include "visual/VisualRenderer.h"

using namespace carve;
using namespace carve::model;

namespace
{
// Two parts from the second bar on. A frame of the song is drawn over one
// flat colour, so what is not that colour was drawn from the song.
struct Fixture
{
    Song song = Song::create ("Overlays");
    Generator lead = song.addGenerator ("Lead", Generator::synthType, nullptr);
    Generator bass = song.addGenerator ("Bass", Generator::synthType, nullptr);
    Pattern tune = lead.addPattern ("Tune", 4.0, nullptr);
    Pattern line = bass.addPattern ("Line", 4.0, nullptr);
    PlaylistClip leadClip { song.getPlaylist().addClip (lead, tune, 4.0, nullptr) };
    PlaylistClip bassClip { song.getPlaylist().addClip (bass, line, 4.0, nullptr) };
    visual::MediaCache cache;

    Fixture()
    {
        song.setVideoShape (Song::VideoShape::landscape, nullptr);   // what frame() draws
        tune.addNote (0.0, 1.0, 60, 127, nullptr);
        tune.addNote (3.0, 1.0, 72, 127, nullptr);
        line.addNote (0.0, 4.0, 36, 127, nullptr);
    }

    VisualLook overlay (const juce::String& type)
    {
        auto row = song.addGenerator ("Overlay", type, nullptr);
        return VisualLook (song.getPlaylist().addVisualClip (row, {}, 0.0, 16.0, nullptr).state);
    }

    juce::Image frame (double seconds, juce::Colour behind, const visual::SpectrumLevels* spectrum = nullptr)
    {
        const auto file = juce::File::createTempFile (".png");
        {
            juce::Image paper (juce::Image::ARGB, visual::videoWidth, visual::videoHeight, true);
            paper.clear (paper.getBounds(), behind);
            juce::FileOutputStream out (file);
            juce::PNGImageFormat().writeImageToStream (paper, out);
        }
        auto backed = song.addGenerator ("Back", Generator::visualSamplerType, nullptr);
        song.getPlaylist().addVisualClip (backed, file, 0.0, 16.0, nullptr);
        juce::Image image (juce::Image::RGB, visual::videoWidth, visual::videoHeight, true);
        {
            juce::Graphics g (image);
            visual::renderFrame (g, image.getBounds().toFloat(), visual::VisualScene::build (song, nullptr), seconds, cache, spectrum);
        }
        song.removeGenerator (backed, nullptr);
        file.deleteFile();
        return image;
    }
};

// How many of every sixteenth pixel are not `behind`.
int marked (const juce::Image& image, juce::Colour behind)
{
    int count = 0;

    for (int y = 0; y < image.getHeight(); y += 4)
        for (int x = 0; x < image.getWidth(); x += 4)
        {
            const auto c = image.getPixelAt (x, y);

            if (std::abs (c.getRed() - behind.getRed()) + std::abs (c.getGreen() - behind.getGreen()) + std::abs (c.getBlue() - behind.getBlue()) > 24)
                ++count;
        }

    return count;
}

const VisualPart& partOf (const std::vector<VisualPart>& parts, const Generator& g)
{
    const auto found = std::find_if (parts.begin(), parts.end(), [&] (const VisualPart& p) { return p.generatorId == g.getId(); });
    REQUIRE (found != parts.end());
    return *found;
}

std::vector<float> sine (double hz, double sampleRate, float level)
{
    std::vector<float> samples ((size_t) visual::spectrumSamplesNeeded);

    for (size_t i = 0; i < samples.size(); ++i)
        samples[i] = level * (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / sampleRate);

    return samples;
}
} // namespace

TEST_CASE ("A video's piano roll reads a placement as it is played", "[visual][overlay]")
{
    Fixture f;

    SECTION ("where it is placed")
    {
        const auto parts = getVisualParts (f.song);
        REQUIRE (parts.size() == 2);
        const auto& notes = partOf (parts, f.lead).notes;
        REQUIRE (notes.size() == 2);
        CHECK (notes[0].start == Catch::Approx (4.0));
        CHECK (notes[1].start == Catch::Approx (7.0));
        CHECK (notes[1].pitch == 72);
    }

    SECTION ("looped, and cut at the clip's end")
    {
        f.leadClip.setLength (4.5, nullptr);
        const auto parts = getVisualParts (f.song);
        const auto& notes = partOf (parts, f.lead).notes;
        REQUIRE (notes.size() == 3);
        CHECK (notes[2].start == Catch::Approx (8.0));
        CHECK (notes[2].end == Catch::Approx (8.5));
    }

    SECTION ("transposed")
    {
        f.leadClip.setTranspose (5, nullptr);
        CHECK (partOf (getVisualParts (f.song), f.lead).notes[0].pitch == 65);
    }

    SECTION ("with its head left out")
    {
        f.leadClip.setOffset (2.0, nullptr);
        const auto parts = getVisualParts (f.song);
        const auto& notes = partOf (parts, f.lead).notes;
        REQUIRE (! notes.empty());
        CHECK (notes[0].pitch == 72);
        CHECK (notes[0].start == Catch::Approx (5.0));
    }

    SECTION ("and says which parts are heard")
    {
        f.bass.setMuted (true, nullptr);
        CHECK_FALSE (partOf (getVisualParts (f.song), f.bass).heard);
        f.bass.setMuted (false, nullptr);
        f.bass.setSoloed (true);
        CHECK (partOf (getVisualParts (f.song), f.bass).heard);
        CHECK_FALSE (partOf (getVisualParts (f.song), f.lead).heard);
    }
}

TEST_CASE ("Only a UTAU singer has a sung line, and it holds the drawn pitch", "[visual][overlay]")
{
    Fixture f;
    auto singer = f.song.addGenerator ("Singer", Generator::utauType, nullptr);
    auto verse = singer.addPattern ("Verse", 4.0, nullptr);
    verse.addNote (0.0, 4.0, 60, 100, nullptr).setLyric (juce::String::fromUTF8 ("a か"), nullptr);
    f.song.getPlaylist().addClip (singer, verse, 8.0, nullptr);
    verse.replaceControllerPoints (Pattern::Controller::singPitch, 0.0, 4.0, { { 1.0, 2.0f }, { 3.0, 2.0f } }, nullptr);

    const auto parts = getVisualParts (f.song);
    CHECK (partOf (parts, f.lead).lines.empty());

    const auto& part = partOf (parts, singer);
    CHECK (part.notes[0].lyric == juce::String::fromUTF8 ("か"));
    REQUIRE (part.lines.size() == 1);
    CHECK (part.lines[0].origin == Catch::Approx (8.0));
    REQUIRE (part.lines[0].segments.size() == 1);
    CHECK (part.lines[0].pitchAt (part.lines[0].segments[0], 2.0) == Catch::Approx (62.0).margin (0.6));   // give or take the vibrato
}

TEST_CASE ("What is drawn from the song leaves the picture under it", "[visual][overlay]")
{
    Fixture f;
    const auto behind = GENERATE (juce::Colours::blue, juce::Colours::white);
    const auto at = f.song.secondsFromBeats (5.0);

    SECTION ("piano roll")
    {
        f.overlay (Generator::visualPianoRollType);
        const auto count = marked (f.frame (at, behind), behind);
        CHECK (count > 100);
        CHECK (count < 320 * 180 / 2);
    }

    SECTION ("spectrum")
    {
        f.overlay (Generator::visualSpectrumType).setStyle (GENERATE (VisualLook::Style::bars, VisualLook::Style::mirror, VisualLook::Style::line), nullptr);
        visual::SpectrumLevels levels;
        levels.fill (0.5f);
        const auto loud = marked (f.frame (at, behind, &levels), behind);
        CHECK (loud > marked (f.frame (at, behind), behind));
        CHECK (loud < 320 * 180 / 2);
    }

    SECTION ("text")
    {
        auto look = f.overlay (Generator::visualTextType);
        CHECK (marked (f.frame (at, behind), behind) == 0);
        look.setText ("Carve\nsong", nullptr);
        const auto count = marked (f.frame (at, behind), behind);
        CHECK (count > 100);
        CHECK (count < 320 * 180 / 2);
    }
}

TEST_CASE ("A piano roll shows one part, or all that are heard", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualPianoRollType);
    look.setBeats (8, nullptr);
    const auto at = f.song.secondsFromBeats (5.0);
    const auto count = [&] { return marked (f.frame (at, juce::Colours::black), juce::Colours::black); };

    // The lead is mute from here on, so the bass is all there is to see of
    // both, and what the lead alone shows is not that.
    const auto both = count();
    f.lead.setMuted (true, nullptr);
    const auto bassOnly = count();
    CHECK (bassOnly != both);

    // A part asked for is shown, muted or not.
    look.setSourceId (f.lead.getId(), nullptr);
    CHECK (count() != bassOnly);

    // One that is gone is not an empty picture.
    look.setSourceId ("gone", nullptr);
    CHECK (count() == bassOnly);
}

TEST_CASE ("The spectrum stands where the sound is", "[visual][overlay]")
{
    using namespace visual;
    const auto sampleRate = GENERATE (44100.0, 48000.0, 96000.0);
    const auto hz = GENERATE (110.0, 1000.0, 8000.0);
    CAPTURE (sampleRate, hz);

    const auto samples = sine (hz, sampleRate, 0.5f);
    const auto levels = spectrumAt (samples.data(), (int) samples.size(), sampleRate);
    const auto loudest = (int) std::distance (levels.begin(), std::max_element (levels.begin(), levels.end()));
    const auto expected = spectrumBands * std::log (hz / spectrumLowHz) / std::log (spectrumHighHz / spectrumLowHz);
    CHECK (std::abs (loudest + 0.5 - expected) <= 2.0);
    CHECK (levels[(size_t) loudest] > 0.5f);

    const std::vector<float> silence ((size_t) spectrumSamplesNeeded);
    for (const auto level : spectrumAt (silence.data(), (int) silence.size(), sampleRate))
        CHECK (level == 0.0f);

    // A song's first frame has nothing before it.
    CHECK (spectrumAt (nullptr, 0, sampleRate)[0] == 0.0f);
}

TEST_CASE ("A clip drawn from the song keeps its look, and stays on a row of its kind", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualTextType);
    const auto usual = VisualLook::defaultPlaceOf (VisualContent::text, Song::VideoShape::landscape);
    CHECK (look.getPlace (VisualContent::text, Song::VideoShape::landscape).position == usual.position);

    look.setPosition (0.25f, nullptr);
    look.setTint (VisualLook::Tint::cyan, nullptr);
    look.setAlign (VisualLook::Align::right, nullptr);
    look.setText ("one\ntwo", nullptr);

    const VisualLook again (juce::ValueTree::fromXml (look.state.toXmlString()));
    CHECK (again.getPlace (VisualContent::text, Song::VideoShape::landscape).position == 0.25f);
    CHECK (again.getTint() == VisualLook::Tint::cyan);
    CHECK (again.getAlign() == VisualLook::Align::right);
    CHECK (again.getText() == "one\ntwo");

    const VisualClip clip (look.state);
    auto pictures = f.song.addGenerator ("Pictures", Generator::visualSamplerType, nullptr);
    auto words = f.song.addGenerator ("Words", Generator::visualTextType, nullptr);
    CHECK_FALSE (clip.fitsOn (pictures));
    CHECK (clip.fitsOn (words));
}

TEST_CASE ("A text is moved across from where its alignment has it, and is where its bounds say", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualTextType);
    look.setText ("Carve\nsong", nullptr);
    look.setAlign (GENERATE (VisualLook::Align::left, VisualLook::Align::centre, VisualLook::Align::right), nullptr);
    const auto bounds = [&] { return visual::getPlacedBounds (visual::VisualScene::build (f.song, nullptr), VisualContent::text, look); };
    const auto unmoved = bounds();
    const auto by = GENERATE (-0.2f, 0.0f, 0.2f);
    look.setAcross (0.5f + by, nullptr);
    look.setPosition (0.5f, nullptr);
    CHECK (std::abs (bounds().getX() - unmoved.getX() - by * (float) visual::videoWidth) < 0.1f);

    const auto image = f.frame (0.1, juce::Colours::black);
    juce::Rectangle<int> drawn;

    for (int y = 0; y < image.getHeight(); y += 2)
        for (int x = 0; x < image.getWidth(); x += 2)
            if (image.getPixelAt (x, y).getPerceivedBrightness() > 0.6f)
                drawn = drawn.isEmpty() ? juce::Rectangle<int> (x, y, 2, 2) : drawn.getUnion ({ x, y, 2, 2 });

    const auto seen = bounds().getIntersection (image.getBounds().toFloat());
    CHECK (std::abs ((float) drawn.getX() - seen.getX()) < 4.0f);
    CHECK (std::abs ((float) drawn.getRight() - seen.getRight()) < 4.0f);
    CHECK (std::abs ((float) drawn.getY() - seen.getY()) < 4.0f);
    CHECK (std::abs ((float) drawn.getBottom() - seen.getBottom()) < 4.0f);
}

TEST_CASE ("A text is drawn in the font it names, and in the usual one where that is missing", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualTextType);
    look.setText ("Carve", nullptr);
    const auto bounds = [&] { return visual::getPlacedBounds (visual::VisualScene::build (f.song, nullptr), VisualContent::text, look); };
    const auto usual = bounds();
    REQUIRE (! usual.isEmpty());

    // A song from before there was a choice says nothing of one.
    CHECK_FALSE (look.state.hasProperty (ids::visualFont));

    // Kept, for the device that has it.
    look.setFont ("No Such Font 4711", nullptr);
    CHECK_FALSE (visual::hasTextFont (look.getFont()));
    CHECK (bounds() == usual);
    CHECK (VisualLook (juce::ValueTree::fromXml (look.state.toXmlString())).getFont() == "No Such Font 4711");

    look.setFont ({}, nullptr);
    CHECK_FALSE (look.state.hasProperty (ids::visualFont));

    const auto fonts = visual::getTextFonts();

    // A machine that builds has a font or two, not any one by name.
    const auto other = std::find_if (fonts.begin(), fonts.end(), [&] (const juce::String& name)
    {
        const auto path = visual::overlay::pathForWords ("Carve", name);
        return ! path->isEmpty() && path->getBounds() != visual::overlay::pathForWords ("Carve")->getBounds();
    });

    if (other == fonts.end())
        SKIP ("only the usual font here");

    INFO (*other);
    const auto before = f.frame (0.1, juce::Colours::black);
    look.setFont (*other, nullptr);
    CHECK (bounds() != usual);

    // The frame an export draws, too.
    const auto after = f.frame (0.1, juce::Colours::black);
    CHECK (marked (after, juce::Colours::black) > 0);
    int differing = 0;

    for (int y = 0; y < after.getHeight(); y += 2)
        for (int x = 0; x < after.getWidth(); x += 2)
            differing += after.getPixelAt (x, y) != before.getPixelAt (x, y) ? 1 : 0;

    CHECK (differing > 0);
}

TEST_CASE ("A text takes a family's bold, and leaves one without it as it is", "[visual][overlay]")
{
    CHECK (visual::chooseTextStyle ({ "Regular", "Italic", "Bold Italic", "Bold" }) == "Bold");
    CHECK (visual::chooseTextStyle ({ "W0", "W3", "W6", "W9" }) == "W6");
    CHECK (visual::chooseTextStyle ({ "Light", "Regular" }) == "Regular");
    CHECK (visual::chooseTextStyle ({ "Light Oblique", "Condensed" }) == "Condensed");
    CHECK (visual::chooseTextStyle ({ "Italic" }) == "Italic");
    CHECK (visual::chooseTextStyle ({}).isEmpty());
}

TEST_CASE ("A text is drawn in the nearest weight its font has, and keeps the one asked for", "[visual][overlay]")
{
    using Styles = std::vector<visual::TextStyle>;
    const juce::StringArray family { "Heavy", "Regular", "Condensed Bold", "Bold Italic", "Bold", "Demi Bold", "Book" };
    CHECK (visual::weighTextStyles (family) == Styles { { "Regular", 400 }, { "Demi Bold", 600 }, { "Bold", 700 }, { "Heavy", 850 } });
    CHECK (visual::weighTextStyles ({ "Thin", "UltraLight" }).front().name == "UltraLight");
    CHECK (visual::chooseTextStyle (family, 100) == "Regular");
    CHECK (visual::chooseTextStyle (family, 600) == "Demi Bold");
    CHECK (visual::chooseTextStyle (family, 900) == "Heavy");
    CHECK (visual::chooseTextStyle ({ "W3", "W6" }, 400) == "W3");
    CHECK (visual::chooseTextStyle ({ "Condensed" }, 400) == "Condensed");   // says no weight
    CHECK (visual::chooseTextStyle ({}, 400).isEmpty());

    Fixture f;
    auto look = f.overlay (Generator::visualTextType);
    look.setText ("Carve", nullptr);
    const auto bold = marked (f.frame (0.1, juce::Colours::darkblue), juce::Colours::darkblue);
    look.setWeight (400, nullptr);
    CHECK (VisualLook (juce::ValueTree::fromXml (look.state.toXmlString())).getWeight() == 400);
    CHECK (visual::getTextStyles ({})[(size_t) visual::findTextStyle ({}, 400)].weight == 400);
    CHECK (marked (f.frame (0.1, juce::Colours::darkblue), juce::Colours::darkblue) < bold);

    look.setWeight (VisualLook::defaultWeight, nullptr);
    CHECK_FALSE (look.state.hasProperty (ids::visualWeight));

    // What the list has selected is what is drawn, whatever the font.
    for (const auto& name : visual::getTextFonts())
        for (const auto& style : visual::getTextStyles (name))
        {
            INFO (name << " " << style.name);
            const auto found = visual::findTextStyle (name, style.weight);
            REQUIRE (found >= 0);

            if (style.weight != VisualLook::defaultWeight)
                CHECK (visual::getTextStyles (name)[(size_t) found] == style);
        }
}

TEST_CASE ("A text's edge and shadow are as strong as they are set", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualTextType);
    look.setText ("Carve\nsong", nullptr);

    // How dark a white frame gets around white words, in all.
    const auto darkness = [&f]
    {
        const auto image = f.frame (0.1, juce::Colours::white);
        double sum = 0.0;

        for (int y = 0; y < image.getHeight(); y += 2)
            for (int x = 0; x < image.getWidth(); x += 2)
                sum += 1.0 - image.getPixelAt (x, y).getPerceivedBrightness();

        return sum;
    };

    // A song from before there was a choice has the edge it had.
    const auto usual = darkness();
    look.setOutline (VisualLook::defaultOutline, nullptr);
    look.setShadow (VisualLook::defaultShadow, nullptr);
    CHECK_FALSE (look.state.hasProperty (ids::visualOutline));
    CHECK_FALSE (look.state.hasProperty (ids::visualShadow));

    look.setOutline (0.0f, nullptr);
    CHECK (darkness() == 0.0);
    look.setOutline (0.25f, nullptr);
    const auto faint = darkness();
    look.setOutline (1.0f, nullptr);
    const auto strong = darkness();
    CHECK (faint > 0.0);
    CHECK (faint < usual);
    CHECK (strong > 1.5 * usual);

    look.setOutline (0.0f, nullptr);
    look.setShadow (0.5f, nullptr);
    const auto shaded = darkness();
    look.setShadow (1.0f, nullptr);
    CHECK (shaded > 0.0);
    CHECK (darkness() > shaded);

    // The shadow of an edge is of the edge's own size, not a slab behind the words.
    look.setOutline (1.0f, nullptr);
    CHECK (darkness() < 2.0 * strong);
    look.setOutline (0.0f, nullptr);

    const VisualLook again (juce::ValueTree::fromXml (look.state.toXmlString()));
    CHECK (again.getOutline() == 0.0f);
    CHECK (again.getShadow() == 1.0f);
}

TEST_CASE ("A colour clip is the whole frame behind the rest, whatever its effect does", "[visual][overlay]")
{
    Fixture f;
    auto look = f.overlay (Generator::visualColourType);
    CHECK (look.getColour() == VisualLook::defaultColour);
    look.setEffect (GENERATE (VisualLook::Effect::none, VisualLook::Effect::spin, VisualLook::Effect::shake, VisualLook::Effect::zoom), nullptr);
    look.setAmount (1.0f, nullptr);
    look.setColour (juce::Colours::teal.withAlpha (0.2f).getARGB(), nullptr);

    const auto again = Song::fromXml (f.song.toXmlString());
    REQUIRE (again);
    CHECK (VisualLook (again->getPlaylist().getVisualClips().front().state).getColour() == juce::Colours::teal.getARGB());
    CHECK (marked (f.frame (0.1, juce::Colours::white), juce::Colours::teal) == 0);
}

TEST_CASE ("A roll of one part can go without its words", "[visual][overlay]")
{
    Fixture f;
    f.tune.getNotes().front().setLyric ("la", nullptr);
    auto look = f.overlay (Generator::visualPianoRollType);
    look.setSourceId (f.lead.getId(), nullptr);

    const auto with = marked (f.frame (2.1, juce::Colours::darkblue), juce::Colours::darkblue);
    look.setShowsLyrics (false, nullptr);
    CHECK (visual::VisualScene::build (f.song, nullptr).words.empty());
    CHECK (marked (f.frame (2.1, juce::Colours::darkblue), juce::Colours::darkblue) < with);
    look.setShowsLyrics (true, nullptr);
    CHECK_FALSE (look.state.hasProperty (ids::visualLyrics));
}

TEST_CASE ("Whoever has words to sing is found, sampled or modelled", "[visual][overlay]")
{
    carve::tests::useTestDictionary();
    Fixture f;
    CHECK (findSinger (getVisualParts (f.song)) == nullptr);

    const auto [type, lyric] = GENERATE (std::pair { Generator::utauType, "la" }, std::pair { Generator::vocalModelType, "la" },
                                         std::pair { Generator::vocalModelEnType, "star" });
    auto singer = f.song.addGenerator ("Voice", type, nullptr);
    auto verse = singer.addPattern ("Verse", 4.0, nullptr);
    verse.addNote (0.0, 1.0, 64, 100, nullptr).setLyric (lyric, nullptr);
    f.song.getPlaylist().addClip (singer, verse, 4.0, nullptr);

    const auto parts = getVisualParts (f.song);
    REQUIRE (findSinger (parts) != nullptr);
    CHECK (findSinger (parts)->generatorId == singer.getId());
}
