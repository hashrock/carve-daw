// The logo a video can end with: after the song, which it leaves alone.

#include <catch2/catch_test_macros.hpp>

#include "PortraitDevice.h"
#include "app/ExportComponent.h"
#include "export/VideoEncoderCommon.h"
#include "visual/LogoEnding.h"

using namespace carve;

namespace
{
juce::Image drawLogo (visual::VideoSize size, double seconds)
{
    juce::Image image (juce::Image::ARGB, size.width, size.height, true, juce::SoftwareImageType());
    juce::Graphics g (image);
    visual::drawLogoEnding (g, image.getBounds().toFloat(), seconds);
    return image;
}

// Where there is anything but black.
juce::Rectangle<int> inkOf (const juce::Image& image)
{
    juce::Rectangle<int> ink;

    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            if (image.getPixelAt (x, y).getBrightness() > 0.2f)
                ink = ink.isEmpty() ? juce::Rectangle<int> (x, y, 1, 1) : ink.getUnion ({ x, y, 1, 1 });

    return ink;
}

bool isSame (const juce::Image& a, const juce::Image& b)
{
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
            if (a.getPixelAt (x, y) != b.getPixelAt (x, y))
                return false;

    return true;
}

struct Tone
{
    juce::File file = juce::File::createTempFile (".wav");
    static constexpr int length = 48000 * 5 / 4;

    Tone()
    {
        juce::AudioBuffer<float> samples (2, length);

        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < length; ++i)
                samples.setSample (c, i, 0.5f);

        std::unique_ptr<juce::OutputStream> out = file.createOutputStream();
        auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (48000)
                                                                       .withNumChannels (2).withBitsPerSample (24));
        REQUIRE (writer != nullptr);
        writer->writeFromAudioSampleBuffer (samples, 0, length);
    }

    ~Tone()  { file.deleteFile(); }
};
}

TEST_CASE ("The logo ends up whole in the middle of either frame, and stays", "[video-logo]")
{
    for (const auto shape : { model::Song::VideoShape::landscape, model::Song::VideoShape::portrait })
    {
        const auto size = visual::getVideoSize (shape);
        const auto last = drawLogo (size, visual::logoSeconds - 1.0 / visual::videoFps);
        const auto ink = inkOf (last);
        INFO (ink.toString());

        // The film's: two thirds of the way across, or nearly three quarters.
        CHECK (ink.getWidth() > size.width * 6 / 10);
        CHECK (ink.getWidth() < size.width * 3 / 4 + 2);
        CHECK (std::abs (ink.getX() - (size.width - ink.getRight())) <= 2);
        CHECK (std::abs (ink.getY() - (size.height - ink.getBottom())) <= 3);
        CHECK (isSame (last, drawLogo (size, 3.6)));

        // Every letter is whole: the v's right arm is as inked as its left.
        const auto unit = (float) ink.getWidth() / 286.67f;
        const auto inkAt = [&] (float x, float y) { return last.getPixelAt (ink.getX() + juce::roundToInt ((x - 5.0f) * unit), ink.getY() + juce::roundToInt ((y - 26.0f) * unit)).getBrightness(); };
        CHECK (inkAt (227.0f, 44.0f) > 0.9f);
        CHECK (inkAt (251.5f, 44.0f) > 0.9f);
        CHECK (inkAt (201.8f, 72.0f) > 0.9f);   // the r's foot

        // Coming to a stop is not a jump: the lines have closed up by then.
        CHECK (inkOf (drawLogo (size, 3.54)).expanded (1).contains (ink));
        CHECK (ink.expanded (1).contains (inkOf (drawLogo (size, 3.54))));

        // On the way there it never leaves the frame.
        for (double t = 0.1; t < 3.6; t += 0.1)
            CHECK (juce::Rectangle<int> (size.width, size.height).reduced (8).contains (inkOf (drawLogo (size, t))));
    }
}

TEST_CASE ("The logo comes after the song, in silence, and changes nothing before", "[video-logo]")
{
    const Tone tone;
    app::VideoEncodeJob plain;
    plain.audioFile = tone.file;
    plain.startSeconds = 2.0;
    plain.lengthSeconds = 1.25;
    plain.paint = [] (juce::Graphics& g, juce::Rectangle<float> area, double seconds)
    {
        g.fillAll (juce::Colours::blue);
        g.setColour (juce::Colours::red);
        g.fillRect (area.withWidth ((float) (seconds - 2.0) * 800.0f));
    };

    auto job = plain;
    job.endsWithLogo = true;

    const auto songFrames = app::video::totalFramesFor (plain);
    CHECK (songFrames == 38);
    CHECK (app::video::totalFramesFor (job) == songFrames + 126);

    app::video::FrameRenderer before (plain), after (job);

    for (int frame = 0; frame < songFrames; ++frame)
        CHECK (isSame (before.render (frame), after.render (frame)));

    // The last picture goes to black, and the corner stays so.
    CHECK (after.render (songFrames).getPixelAt (4, 4) == juce::Colours::red);
    const auto half = after.render (songFrames + 5).getPixelAt (4, 4).getRed();
    CHECK (half > 60);
    CHECK (half < 180);
    CHECK (after.render (songFrames + 9).getPixelAt (4, 4) == juce::Colours::black);
    CHECK (inkOf (after.render (songFrames + 125)).getWidth() > 700);

    app::video::MixdownReader heard (tone.file), padded (tone.file, app::video::silenceAfter (job));
    CHECK (app::video::silenceAfter (plain) == 0.0);
    CHECK (heard.getTotalSamples() == Tone::length);
    CHECK (padded.getTotalSamples() == Tone::length + 201600);

    std::vector<float> all, block;

    while (! padded.isFinished())
    {
        padded.read (block, 4096);
        REQUIRE (! block.empty());
        all.insert (all.end(), block.begin(), block.end());
    }

    REQUIRE ((int) all.size() == 2 * (Tone::length + 201600));

    for (size_t i = 0; i < all.size(); ++i)
        if (std::abs (all[i] - (i < 2 * (size_t) Tone::length ? 0.5f : 0.0f)) > 0.001f)
            FAIL ("sample " << i << " is " << all[i]);
}

TEST_CASE ("The export dialog offers the logo for a video, and remembers it", "[video-logo]")
{
    if (! app::canEncodeVideo())
        SKIP ("nothing to write a video with here");

    const test::Device device;
    auto song = model::Song::create ("Logo");
    auto words = song.addGenerator ("Words", model::Generator::visualTextType, nullptr);
    song.getPlaylist().addVisualClip (words, {}, 0.0, 8.0, nullptr);

    const auto find = [] (app::ExportComponent& dialog, const juce::String& words_)
    {
        juce::ToggleButton* found = nullptr;
        const std::function<void (juce::Component&)> look = [&] (juce::Component& in)
        {
            for (auto* child : in.getChildren())
            {
                if (auto* button = dynamic_cast<juce::ToggleButton*> (child); button != nullptr && button->isVisible() && button->getButtonText() == words_)
                    found = button;

                look (*child);
            }
        };
        look (dialog);
        return found;
    };

    const auto logo = TRANS ("End with the Carve logo (+4 s)"), dither = TRANS ("Dither (TPDF) at 16 bit");

    {
        app::ExportComponent dialog (song, false);
        CHECK (find (dialog, logo) == nullptr);
        CHECK (find (dialog, dither) != nullptr);
        dialog.chooseVideo();
        CHECK (find (dialog, dither) == nullptr);
        REQUIRE (find (dialog, logo) != nullptr);
        CHECK_FALSE (find (dialog, logo)->getToggleState());   // not unless asked for
        find (dialog, logo)->setToggleState (true, juce::sendNotificationSync);
        find (dialog, logo)->onClick();
        test::checkNothingOverlaps (dialog);
    }

    app::ExportComponent again (song, false);
    again.chooseVideo();
    REQUIRE (find (again, logo) != nullptr);
    CHECK (find (again, logo)->getToggleState());
}
