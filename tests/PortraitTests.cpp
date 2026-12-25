// A singer's portrait (src/visual/Portrait.h): found in the zip it came in,
// its mouths and eyes found by their names or their shapes, and put together
// for each moment. The characters are made here, or by carve-core's tests
// (fuzz/corpus/psd): none of those artists hand out may be handed on.

#include <set>

#include <catch2/catch_test_macros.hpp>

#include "model/VisualNotes.h"
#include "TestDictionary.h"
#include "visual/Portrait.h"
#include "visual/ShortVideo.h"
#include "ZipBuilder.h"

using namespace carve::visual;
using carve::tests::ZipBuilder;

namespace
{

juce::String u8 (const char* text)  { return juce::String (juce::CharPointer_UTF8 (text)); }

struct Scratch
{
    Scratch() : folder (juce::File::createTempFile ("portrait")) { folder.createDirectory(); }
    ~Scratch() { folder.deleteRecursively(); }

    juce::File write (const juce::String& name, const juce::MemoryBlock& data) const
    {
        const auto file = folder.getChildFile (name);
        file.replaceWithData (data.getData(), data.getSize());
        return file;
    }

    juce::File folder;
};

// A part of a character on a 20x40 canvas: one rectangle of one colour.
std::string png (juce::Rectangle<int> area, juce::Colour colour)
{
    juce::Image image (juce::Image::ARGB, 20, 40, true, juce::SoftwareImageType());

    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
            image.setPixelAt (x, y, colour);

    juce::MemoryOutputStream out;
    juce::PNGImageFormat().writeImageToStream (image, out);
    return { static_cast<const char*> (out.getData()), out.getDataSize() };
}

const auto skin = juce::Colours::beige, red = juce::Colours::red, blue = juce::Colours::blue, green = juce::Colours::green;

// Mouths are 4 wide from (8, 20), eyes 8 wide from (6, 10); each as tall as said.
std::string mouth (int height)  { return png ({ 8, 20, 4, height }, red); }
std::string eyes (int height)   { return png ({ 6, 10, 8, height }, blue); }

ZipBuilder character()
{
    ZipBuilder zip;
    zip.add ("c/体/デフォルト.png", png ({ 2, 4, 16, 36 }, skin), carve::tests::utf8Flag);
    return zip;
}

std::unique_ptr<PortraitDrawing> open (const juce::File& file)
{
    const auto sources = findPortraits (file);
    REQUIRE (sources.size() == 1);
    auto problem = PortraitDrawing::Problem::none;
    auto drawing = PortraitDrawing::open (file, sources.front(), problem);
    CHECK ((drawing != nullptr) == (problem == PortraitDrawing::Problem::none));
    return drawing;
}

juce::String nameOf (const PortraitDrawing& drawing, int part)
{
    return part < 0 ? juce::String ("-") : drawing.getParts()[(size_t) part].name;
}

juce::String describe (const PortraitDrawing& drawing)
{
    const auto& look = drawing.getGuess().look;
    juce::StringArray names;

    for (const auto part : look.mouths)
        names.add (nameOf (drawing, part));

    names.add (nameOf (drawing, look.eyesOpen));
    names.add (nameOf (drawing, look.eyesClosed));
    return names.joinIntoString (" ");
}

std::vector<PortraitPart> layersOf (std::initializer_list<const char*> names)
{
    std::vector<PortraitPart> parts;

    for (const auto* name : names)
        parts.push_back ({ u8 (name), (int) names.size(), false });

    parts.push_back ({ u8 ("口"), -1, true });
    return parts;
}

// A singer with a note a beat, half a second each: what the mouth is at in
// the middle of every quarter of a beat. "N" is shut.
juce::String mouthsOf (const char* type, std::initializer_list<const char*> lyrics)
{
    using namespace carve::model;
    auto song = Song::create ("Mouths");
    auto singer = song.addGenerator ("Singer", type, nullptr);
    auto pattern = singer.addPattern ("A", (double) lyrics.size() + 1.0, nullptr);
    double at = 0.0;

    for (const auto* lyric : lyrics)
    {
        pattern.addNote (at, 1.0, 60, 100, nullptr).setLyric (u8 (lyric), nullptr);
        at += 1.0;
    }

    song.getPlaylist().addClip (singer, pattern, 4.0, nullptr);
    const auto parts = getVisualParts (song);
    REQUIRE (parts.size() == 1);

    juce::String seen;

    for (int i = 0; i < ((int) lyrics.size() + 1) * 4; ++i)
        seen << juce::String::charToString ("aiueoN"[(int) parts.front().getMouthAt (4.125 + i * 0.25)]);

    // Nothing is sung before the clip.
    CHECK (parts.front().getMouthAt (1.0) == MouthShape::closed);

    for (size_t i = 1; i < parts.front().mouths.size(); ++i)
        CHECK (parts.front().mouths[i - 1].end <= parts.front().mouths[i].start);

    return seen;
}

} // namespace

TEST_CASE ("The mouth is at the vowel that is sung", "[portrait]")
{
    using carve::model::Generator;

    // か, held on, ん, a stop, and み with the lips shut before it.
    CHECK (mouthsOf (Generator::utauType, { "か", "ー", "ん", "そ" }) == "aaaaaaaaNNNNooooNNNN");
    CHECK (mouthsOf (Generator::utauType, { "a し", "ふ_C4", "ke", "R" }) == "iiiiuuuueeeeNNNNNNNN");
    CHECK (mouthsOf (Generator::utauType, { "あ", "っ", "い" }) == "aaaaNNNNiiiiNNNN");
    CHECK (mouthsOf (Generator::utauType, { "노", "래" }) == "ooooeeeeNNNN");

    // A synth's notes have words and no mouth.
    CHECK (mouthsOf (Generator::synthType, { "あ" }) == "NNNNNNNN");
}

TEST_CASE ("The lips meet before a ma, a ba and a pa, and for no other sound", "[portrait]")
{
    using namespace carve::model;
    auto song = Song::create ("Lips");
    auto singer = song.addGenerator ("Singer", Generator::utauType, nullptr);
    auto pattern = singer.addPattern ("A", 4.0, nullptr);

    for (const auto& [at, lyric] : { std::pair (0.0, "あ"), std::pair (1.0, "ま"), std::pair (2.0, "た") })
        pattern.addNote (at, 1.0, 60, 100, nullptr).setLyric (u8 (lyric), nullptr);

    song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);
    const auto part = getVisualParts (song).front();

    // Half a second a beat: how long the mouth is shut round each note.
    const auto shut = [&part] (double from, double to)
    {
        double beats = 0.0;

        for (double at = from; at < to; at += 0.01)
            beats += part.getMouthAt (at) == MouthShape::closed ? 0.01 : 0.0;

        return beats * 500.0;
    };

    CHECK (shut (0.7, 1.3) > 30.0);
    CHECK (shut (0.7, 1.3) < 160.0);
    CHECK (shut (1.7, 2.3) == 0.0);
}

TEST_CASE ("The mouth of an English singer", "[portrait]")
{
    carve::tests::useTestDictionary();
    const auto seen = mouthsOf (carve::model::Generator::vocalModelEnType, { "star", "my" });
    INFO (seen);
    CHECK (seen.substring (1, 3) == "aa");

    // A diphthong gets to where it goes.
    CHECK (seen.substring (5, 6) == "a");
    CHECK (seen.substring (7, 8) == "i");
    CHECK (seen.endsWith ("NNN"));
}

TEST_CASE ("A short video's singer stands behind the notes and sings", "[portrait]")
{
    using namespace carve::model;
    const auto drawing = open (juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile ("psd/mouths.psd"));
    REQUIRE (drawing != nullptr);

    auto song = Song::create ("Short");
    auto singer = song.addGenerator ("Singer", Generator::utauType, nullptr);
    auto pattern = singer.addPattern ("A", 4.0, nullptr);
    pattern.addNote (0.0, 1.0, 60, 100, nullptr).setLyric (u8 ("あ"), nullptr);
    song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);

    ShortVideo video;
    video.portrait = std::make_shared<PortraitPicture> (*drawing, drawing->getGuess().look);
    video.portraitSize = 0.5f;
    const auto scene = buildShortVideo (song, video);
    REQUIRE (scene.singer.has_value());
    CHECK (scene.singer->generatorId == singer.getId());

    const auto place = scene.singer->place;
    CHECK (place.getBottom() == 1280.0f);
    CHECK (place.getHeight() == 640.0f);
    CHECK (std::abs (place.getCentreX() - 360.0f) < 0.5f);

    // Larger than there is room for under the notes: nearer, not higher.
    video.portraitSize = 1.5f;
    CHECK (getPortraitPlace (video, scene.size).getY() == 0.36f * 1280.0f);
    CHECK (getPortraitPlace (video, scene.size).getHeight() == 1920.0f);

    const auto greenAt = [&] (double beat)
    {
        MediaCache cache;
        juce::Image image (juce::Image::RGB, 720, 1280, true);
        juce::Graphics g (image);
        renderFrame (g, image.getBounds().toFloat(), scene, song.secondsFromBeats (beat), cache);

        // The lower lip of あ, on the canvas of 16 by 16 from (2, 2).
        const auto x = place.getX() + place.getWidth() * (7.5f - 2.0f) / 12.0f, y = place.getY() + place.getHeight() * (13.5f - 2.0f) / 14.0f;
        return (int) image.getPixelAt ((int) x, (int) y).getGreen();
    };

    CHECK (greenAt (0.5) < 80);
    CHECK (greenAt (1.5) > 200);
}

TEST_CASE ("A drawing in layers opens with its mouths and eyes found", "[portrait]")
{
    const auto drawing = open (juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile ("psd/mouths.psd"));
    REQUIRE (drawing != nullptr);
    CHECK (drawing->getSize() == juce::Rectangle<int> (16, 16));

    // The eyes' group is named in Shift_JIS.
    CHECK (describe (*drawing) == u8 ("*あ *い *う *え *お *閉じ *普通 *閉じ"));

    const auto& look = drawing->getGuess().look;
    CHECK (drawing->getMovingArea (look) == juce::Rectangle<int>::leftTopRightBottom (4, 4, 12, 14));
    CHECK_FALSE (drawing->isApproximate (look));

    const PortraitPicture picture (*drawing, look);
    REQUIRE (picture.isValid());

    // The figure without the room round it: from (2, 2) of the canvas.
    CHECK (picture.getWidth() == 12);
    CHECK (picture.getHeight() == 14);

    const auto sung = picture.at (MouthShape::a, false), shut = picture.at (MouthShape::closed, true);
    CHECK (sung.getPixelAt (5, 11).getRed() > 200);
    CHECK (sung.getPixelAt (5, 11).getGreen() < 80);
    CHECK (shut.getPixelAt (5, 11).getGreen() > 200);
    CHECK (sung.getPixelAt (5, 3).getBlue() > 200);
    CHECK (sung.getPixelAt (5, 3).getRed() < 80);
    CHECK (shut.getPixelAt (5, 3).getRed() > 200);
    CHECK (shut.getPixelAt (5, 4).getRed() < 80);
}

TEST_CASE ("A mouth put right by hand takes the place of the one found", "[portrait]")
{
    const auto drawing = open (juce::File (CARVE_FUZZ_CORPUS_DIR).getChildFile ("psd/mouths.psd"));
    REQUIRE (drawing != nullptr);
    auto look = drawing->getGuess().look;
    look.mouths[(size_t) MouthShape::closed] = look.mouths[(size_t) MouthShape::a];

    const auto shown = drawing->paint (look, MouthShape::closed, false, drawing->getSize());
    CHECK (shown.getPixelAt (7, 13).getGreen() < 80);

    // None at all: as it was saved.
    const auto still = drawing->paint ({}, MouthShape::a, true, drawing->getSize());
    CHECK (still.getPixelAt (7, 13).getGreen() > 200);
}

TEST_CASE ("Mouths without a vowel's name are told by their shapes", "[portrait]")
{
    const auto parts = layersOf ({ "むふ", "ほあー", "ほー", "お", "ω", "んー" });
    const std::vector<bool> shown (parts.size(), true);

    const auto found = guess::fromLayers (parts, shown, [] (int i) -> guess::Outline
    {
        switch (i)
        {
            case 0:   return { 50, 4, 0.2f };       // a line
            case 1:   return { 60, 40, 0.8f };
            case 2:   return { 20, 18, 0.8f };
            case 4:   return { 60, 40, 0.8f };      // a face, not a vowel
            default:  return { 25, 30, 0.8f };
        }
    });

    CHECK (found.look.mouths == std::array<int, 6> { 1, 2, 2, 2, 3, 5 });
    CHECK (found.look.eyesOpen == -1);
}

TEST_CASE ("The vowels of a mouth go by any of the names they are given", "[portrait]")
{
    CHECK (guess::vowelNamed (guess::plainName (u8 ("*あ:flipx"))) == MouthShape::a);
    CHECK (guess::vowelNamed (guess::plainName (u8 ("ウ"))) == MouthShape::u);
    CHECK (guess::vowelNamed (guess::plainName (u8 ("！Ｅ").replace (u8 ("！"), "!"))) == MouthShape::e);
    CHECK (guess::vowelNamed (guess::plainName ("mouth_o")) == MouthShape::o);
    CHECK_FALSE (guess::vowelNamed (guess::plainName (u8 ("ああ"))).has_value());
    CHECK (guess::closedEyesRank (guess::plainName (u8 ("*閉じ"))) == 0);
    CHECK (guess::closedEyesRank (u8 ("普通")) == -1);
}

TEST_CASE ("Pictures in folders: the vowels by name, shut by the smallest", "[portrait]")
{
    const Scratch scratch;
    const auto flag = carve::tests::utf8Flag;
    auto zip = character();
    zip.add ("c/目/デフォルト.png", eyes (4), flag).add ("c/目/デフォルト.0.png", eyes (4), flag).add ("c/目/デフォルト.1.png", eyes (1), flag);
    zip.add ("c/口/デフォルト.png", mouth (3), flag);

    for (const auto& [vowel, height] : { std::pair ("a", 8), std::pair ("i", 2), std::pair ("u", 3), std::pair ("e", 4), std::pair ("o", 6) })
        zip.add (std::string ("c/口/歌.") + vowel + ".png", mouth (height), flag);

    zip.add ("c/口/歌.png", mouth (8), flag).add ("c/口/歌.0.png", mouth (1), flag);

    // Hair goes over the eyes, and is half clear.
    zip.add ("c/髪/普通.png", png ({ 2, 4, 16, 7 }, green), flag).add ("c/髪/普通.ini", "opacity=0.5\r\nblend=3\r\n", flag);
    zip.add ("c/readme.txt", "terms", flag).add ("__MACOSX/c/._readme.txt", "x", flag);

    const auto file = scratch.write ("c.zip", zip.build());
    const auto drawing = open (file);
    REQUIRE (drawing != nullptr);
    CHECK (describe (*drawing) == u8 ("歌.a 歌.i 歌.u 歌.e 歌.o 歌.0 デフォルト.0 デフォルト.1"));

    const auto& look = drawing->getGuess().look;
    CHECK (drawing->getMovingArea (look) == juce::Rectangle<int>::leftTopRightBottom (6, 10, 14, 28));

    const auto shown = drawing->paint (look, MouthShape::o, false, drawing->getSize());
    CHECK (shown.getPixelAt (9, 25) == red);
    CHECK (shown.getPixelAt (9, 26) == skin);
    CHECK (shown.getPixelAt (9, 12) == blue);

    // Multiplied by a green (0, 128, 0), half way: the blue under it halves.
    CHECK (std::abs (shown.getPixelAt (9, 10).getBlue() - 128) <= 1);

    const auto notes = findPortraitNotes (file);
    REQUIRE (notes.size() == 1);
    CHECK (notes.front().path == "c/readme.txt");
}

TEST_CASE ("Pictures in folders: the first look of the preset, and a mouth in stages", "[portrait]")
{
    const Scratch scratch;

    // Shift_JIS names: 体 目 口 他 as Japanese Windows zips them.
    const std::string body ("\x91\xcc"), eye ("\x96\xda"), mouths ("\x8c\xfb"), others ("\x91\xbc");
    ZipBuilder zip;
    zip.add (body + "/a.png", png ({ 0, 0, 20, 40 }, skin)).add (body + "/b.png", png ({ 0, 0, 20, 40 }, green));
    zip.add (eye + "/x.png", eyes (4)).add (eye + "/x.0.png", eyes (2)).add (eye + "/x.1.png", eyes (4));

    for (int i = 0; i < 6; ++i)
        zip.add (mouths + "/m." + std::to_string (i) + ".png", mouth (6 - i));

    zip.add (mouths + "/m.png", mouth (6)).add (others + "/star.png", png ({ 0, 0, 2, 2 }, blue));
    zip.add ("preset.ini", "[one]\r\n" + body + "=b.png\r\n" + eye + "=x.png\r\n" + mouths + "=m.png\r\n" + others + "1=star.png\r\n[two]\r\n" + body + "=a.png\r\n");

    const auto drawing = open (scratch.write ("sjis.zip", zip.build()));
    REQUIRE (drawing != nullptr);

    // Six stages, the fifth of them wide open; the plain one and the wide one
    // are one picture. The eyes shut on the lower.
    const auto names = juce::StringArray::fromTokens (describe (*drawing), " ", "");
    CHECK (names[5] == "m.5");
    CHECK (names[1] == "m.3");
    CHECK (names[7] == "x.0");
    CHECK ((names[0] == "m" || names[0] == "m.0"));

    const auto shown = drawing->paint (drawing->getGuess().look, MouthShape::a, false, drawing->getSize());
    CHECK (shown.getPixelAt (1, 1) == blue);
    CHECK (shown.getPixelAt (1, 5) == green);
}

TEST_CASE ("A zip may hold several characters, or none", "[portrait]")
{
    const Scratch scratch;
    auto zip = character();
    zip.add ("c/目/a.png", eyes (4), carve::tests::utf8Flag).add ("c/口/a.png", mouth (4), carve::tests::utf8Flag);
    zip.add ("c/Drawn.PSD", "8BPS").add ("other.psb", "no");

    const auto file = scratch.write ("two.zip", zip.build());
    const auto sources = findPortraits (file);
    REQUIRE (sources.size() == 3);
    CHECK (sources[0].name == "Drawn");
    CHECK (sources[1].name == "other");
    CHECK (sources[2].name == "c");
    CHECK (sources[2].kind == PortraitSource::Kind::pictures);

    auto problem = PortraitDrawing::Problem::none;
    CHECK (PortraitDrawing::open (file, sources[1], problem) == nullptr);
    CHECK (problem == PortraitDrawing::Problem::cannotRead);

    CHECK (findPortraits (scratch.write ("voice.zip", ZipBuilder().add ("oto.ini", "a.wav=").build())).empty());
    CHECK (findPortraits (scratch.write ("not.zip", juce::MemoryBlock ("hello", 5))).empty());
}

TEST_CASE ("A figure made smaller keeps its mouths where they were", "[portrait]")
{
    const Scratch scratch;
    const auto flag = carve::tests::utf8Flag;
    auto zip = character();
    zip.add ("c/目/a.png", eyes (4), flag).add ("c/口/あ.png", mouth (8), flag).add ("c/口/い.png", mouth (2), flag);

    const auto drawing = open (scratch.write ("c.zip", zip.build()));
    REQUIRE (drawing != nullptr);

    const PortraitPicture whole (*drawing, drawing->getGuess().look);
    CHECK (whole.getHeight() == 36);
    CHECK (whole.shrunkTo (100).getHeight() == 36);

    for (const auto height : { 18, 13, 5, 1 })
    {
        const auto small = whole.shrunkTo (height);
        CHECK (small.getHeight() == height);

        for (const auto shape : { MouthShape::a, MouthShape::closed })
        {
            // The same as the moment made smaller whole.
            const auto shown = small.at (shape, false);
            const auto expected = whole.at (shape, false).rescaled (small.getWidth(), height, juce::Graphics::highResamplingQuality);

            if (height == 18)
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < small.getWidth(); ++x)
                        CHECK (std::abs (shown.getPixelAt (x, y).getGreen() - expected.getPixelAt (x, y).getGreen()) <= 40);

            CHECK (shown.getPixelAt (0, 0).getAlpha() == 255);
        }
    }
}

TEST_CASE ("It blinks now and then, and the same way each time", "[portrait]")
{
    int blinks = 0, shutFrames = 0;
    bool was = false;
    std::set<int> phases;

    for (int frame = 0; frame < 30 * 120; ++frame)
    {
        const auto shut = isBlinkingAt (frame / 30.0);
        CHECK (shut == isBlinkingAt (frame / 30.0));
        shutFrames += shut ? 1 : 0;

        if (shut && ! was)
        {
            ++blinks;
            phases.insert (frame % 120);
        }

        was = shut;
    }

    CHECK (blinks == 30);
    CHECK (shutFrames >= 30 * 3);
    CHECK (shutFrames <= 30 * 4);
    CHECK (phases.size() > 10);
    CHECK_FALSE (isBlinkingAt (-1.0));
}
