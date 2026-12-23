// The Video window's picture: every video track a layer, the playlist's top
// row in front. Two rows here -- a flipbook over a backdrop -- so what shows
// through where the upper one is clear, and what does not, can be seen.

#include "app/VideoWindow.h"
#include "playground/Story.h"
#include "visual/Flipbook.h"

using namespace carve;
using visual::Flipbook;

namespace
{
    juce::File scratch (const juce::String& name)
    {
        auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-playground-video");
        folder.createDirectory();
        return folder.getChildFile (name);
    }

    // A full-frame picture with no clear pixel: what a photo or a JPG is.
    juce::File backdrop()
    {
        juce::Image image (juce::Image::ARGB, visual::videoWidth, visual::videoHeight, true);
        {
            juce::Graphics g (image);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1d4e89), 0.0f, 0.0f,
                                                     juce::Colour (0xffe0a24f), 0.0f, (float) visual::videoHeight, false));
            g.fillAll();

            g.setColour (juce::Colours::white.withAlpha (0.25f));
            for (int x = 0; x < visual::videoWidth; x += 80)
                g.fillRect (x, 0, 2, visual::videoHeight);
        }

        auto file = scratch ("backdrop.png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat().writeImageToStream (image, out);
        return file;
    }

    // A ball drawn in a flipbook, on no paper (the way one starts) or white.
    juce::File ball (bool clearPaper)
    {
        Flipbook book;
        book.setHasPaper (! clearPaper);
        book.setPaperColour (juce::Colours::white);

        Flipbook::Brush brush;
        brush.colour = 2;
        brush.size = 10;

        const juce::Point<int> centre (Flipbook::width / 2, Flipbook::height / 2);

        for (int r = 4; r <= 60; r += 4)
            for (int i = 0; i < 48; ++i)
            {
                const auto a = juce::MathConstants<float>::twoPi * (float) i / 48.0f;
                const auto b = juce::MathConstants<float>::twoPi * (float) (i + 1) / 48.0f;
                book.drawLine (0, 0,
                               centre + juce::Point<int> (juce::roundToInt (r * std::cos (a)), juce::roundToInt (r * std::sin (a))),
                               centre + juce::Point<int> (juce::roundToInt (r * std::cos (b)), juce::roundToInt (r * std::sin (b))),
                               brush);
            }

        auto file = scratch (clearPaper ? "ball-clear.gif" : "ball-white.gif");
        visual::getSharedMediaCache().invalidate (file);
        book.save (file);
        return file;
    }

    struct VideoOptions
    {
        bool clearPaper = true;
        bool backdropOnTop = false;   // the backdrop's row dragged above the flipbook's
        bool portrait = false;        // the song's frame upright, as a short video
    };

    class VideoHarness : public juce::Component
    {
    public:
        explicit VideoHarness (VideoOptions options)
        {
            auto titles = song.addGenerator ("Titles", model::Generator::visualSamplerType, nullptr);
            auto back = song.addGenerator ("Backdrop", model::Generator::visualSamplerType, nullptr);

            song.getPlaylist().addVisualClip (titles, ball (options.clearPaper), 0.0, 4.0, nullptr);
            song.getPlaylist().addVisualClip (back, backdrop(), 0.0, 4.0, nullptr);

            if (options.backdropOnTop)
                song.moveGenerator (back, 0, nullptr);

            if (options.portrait)
                song.setVideoShape (model::Song::VideoShape::portrait, nullptr);

            scene = visual::VisualScene::build (song, nullptr);
            view.getScene = [this]() -> const visual::VisualScene& { return scene; };
            view.getPositionSeconds = [] { return 0.5; };
            addAndMakeVisible (view);
            setSize (scene.size.width / 2, scene.size.height / 2);
        }

        void resized() override  { view.setBounds (getLocalBounds()); }

    private:
        model::Song song = model::Song::create ("Video");
        visual::VisualScene scene;
        app::VideoView view;
    };

    // Every effect across a beat and into the next: a row each, a column a
    // sixteenth, from a clip that starts part way into the beat before.
    class EffectSheet : public juce::Component
    {
    public:
        explicit EffectSheet (float amountToUse, bool withTempoChange) : amount (amountToUse)
        {
            auto titles = song.addGenerator ("Titles", model::Generator::visualSamplerType, nullptr);
            clip = song.getPlaylist().addVisualClip (titles, backdrop(), 0.7, 8.0, nullptr).state;
            clip.setProperty (model::ids::amount, amount, nullptr);

            if (withTempoChange)
                song.addTempoChange (1.5, 63.0, nullptr);

            setSize (labelWidth + columns * (cellWidth + gap), headerHeight + rows * (cellHeight + gap));
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1e1e22));
            g.setFont (juce::FontOptions (12.0f));

            for (int column = 0; column < columns; ++column)
            {
                g.setColour (juce::Colours::white);
                g.drawText (juce::String (1.0 + column * 0.25, 2), cellAt (0, column).withY (0).withHeight (headerHeight), juce::Justification::centred);
            }

            for (int row = 0; row < rows; ++row)
            {
                g.setColour (juce::Colours::white);
                g.drawText (model::VisualLook::getEffectNames()[row + 1], 4, cellAt (row, 0).getY(), labelWidth, cellHeight, juce::Justification::centredLeft);
                model::VisualLook (clip).setEffect ((model::VisualLook::Effect) (row + 1), nullptr);
                const auto scene = visual::VisualScene::build (song, nullptr);

                for (int column = 0; column < columns; ++column)
                    visual::renderFrame (g, cellAt (row, column).toFloat(), scene, song.secondsFromBeats (1.0 + column * 0.25), visual::getSharedMediaCache());
            }
        }

    private:
        static constexpr int rows = 7, columns = 9, cellWidth = 128, cellHeight = 72, gap = 4, labelWidth = 60, headerHeight = 20;

        static juce::Rectangle<int> cellAt (int row, int column)
        {
            return { labelWidth + column * (cellWidth + gap), headerHeight + row * (cellHeight + gap), cellWidth, cellHeight };
        }

        float amount;
        model::Song song = model::Song::create ("Video");
        juce::ValueTree clip;
    };

    carve::playground::Factory video (VideoOptions options)
    {
        return [options] { return std::make_unique<VideoHarness> (options); };
    }
}

CARVE_STORY ("Video", "VideoView")
{
    story.add ("Flipbook on clear paper over a backdrop", video ({}));
    story.add ("Backdrop row moved to the top", video ({ .backdropOnTop = true }));
    story.add ("Flipbook on white paper over a backdrop", video ({ .clearPaper = false }));
    story.add ("Upright, as a short video", video ({ .portrait = true }));
    story.add ("Effects, beat by beat", [] { return std::make_unique<EffectSheet> (0.5f, false); });
    story.add ("Effects, over a tempo change", [] { return std::make_unique<EffectSheet> (0.5f, true); });
}
