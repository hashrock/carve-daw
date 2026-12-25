// The Video window's picture: every video track a layer, the playlist's top
// row in front. Two rows here -- a flipbook over a backdrop -- so what shows
// through where the upper one is clear, and what does not, can be seen.

#include "app/VideoWindow.h"
#include "playground/Story.h"
#include "OverlaySong.h"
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
    juce::File backdrop (visual::VideoSize size = {})
    {
        juce::Image image (juce::Image::ARGB, size.width, size.height, true);
        {
            juce::Graphics g (image);
            g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1d4e89), 0.0f, 0.0f,
                                                     juce::Colour (0xffe0a24f), 0.0f, (float) size.height, false));
            g.fillAll();

            g.setColour (juce::Colours::white.withAlpha (0.25f));
            for (int x = 0; x < size.width; x += 80)
                g.fillRect (x, 0, 2, size.height);
        }

        auto file = scratch (size.height > size.width ? "backdrop-upright.png" : "backdrop.png");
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

        const juce::Point<int> centre = book.getCanvas().getCentre();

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

            song.setVideoShape (options.portrait ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape, nullptr);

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

    // The Video window's content: the switch over the picture.
    class PanelHarness : public juce::Component
    {
    public:
        explicit PanelHarness (bool portrait)
        {
            auto back = song.addGenerator ("Backdrop", model::Generator::visualSamplerType, nullptr);
            const auto shape = portrait ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape;
            song.getPlaylist().addVisualClip (back, backdrop (visual::getVideoSize (shape)), 0.0, 4.0, nullptr);
            song.setVideoShape (shape, nullptr);
            scene = visual::VisualScene::build (song, nullptr);

            panel = std::make_unique<app::VideoPanel> (scene.size);
            panel->getView().getScene = [this]() -> const visual::VisualScene& { return scene; };
            panel->getView().getPositionSeconds = [] { return 0.5; };
            addAndMakeVisible (*panel);
            const auto size = panel->getSizeFor (640);
            setSize (size.x, size.y);
        }

        void resized() override  { panel->setBounds (getLocalBounds()); }

    private:
        model::Song song = model::Song::create ("Video");
        visual::VisualScene scene;
        std::unique_ptr<app::VideoPanel> panel;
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
            song.setVideoShape (model::Song::VideoShape::landscape, nullptr);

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

    // What is drawn from the song, over a picture.
    struct OverlayOptions
    {
        enum class What { singer, allParts, bars, mirror, line, words, shortVideo } what = What::singer;
        bool portrait = false;
        bool pale = false;     // over a white picture
        double seconds = 2.4;
        bool isEdged = false;  // the words, light with a strong edge and a shadow
    };

    class OverlayHarness : public juce::Component
    {
    public:
        explicit OverlayHarness (OverlayOptions o)
        {
            using What = OverlayOptions::What;
            using Type = model::Generator;
            auto back = demo.song.addGenerator ("Backdrop", Type::visualSamplerType, nullptr);
            demo.song.getPlaylist().addVisualClip (back, o.pale ? paleBackdrop (o.portrait)
                                                                   : backdrop (visual::getVideoSize (o.portrait ? model::Song::VideoShape::portrait
                                                                                                                : model::Song::VideoShape::landscape)),
                                                           0.0, 8.0, nullptr);

            demo.song.setVideoShape (o.portrait ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape, nullptr);

            if (o.what == What::singer || o.what == What::shortVideo)
                demo.addOverlay (Type::visualPianoRollType).setSourceId (demo.singer.getId(), nullptr);

            if (o.what == What::allParts)
                demo.addOverlay (Type::visualPianoRollType);

            if (o.what == What::bars || o.what == What::mirror || o.what == What::line || o.what == What::shortVideo)
                demo.addOverlay (Type::visualSpectrumType).setStyle (o.what == What::mirror ? model::VisualLook::Style::mirror
                                                                   : o.what == What::line   ? model::VisualLook::Style::line
                                                                                            : model::VisualLook::Style::bars, nullptr);

            if (o.what == What::words || o.what == What::shortVideo)
            {
                auto words = demo.addOverlay (Type::visualTextType);
                words.setText (juce::String::fromUTF8 ("きらきらひかる\nCarve feat. UTAU"), nullptr);

                if (o.isEdged)
                {
                    words.setWeight (400, nullptr);
                    words.setOutline (0.8f, nullptr);
                    words.setShadow (0.8f, nullptr);
                }
            }

            scene = visual::VisualScene::build (demo.song, nullptr);
            view.getScene = [this]() -> const visual::VisualScene& { return scene; };
            view.getPositionSeconds = [at = o.seconds] { return at; };
            view.getSpectrum = [] { return spectrumOfAChord(); };
            addAndMakeVisible (view);
            setSize (scene.size.width / 2, scene.size.height / 2);
        }

        void resized() override  { view.setBounds (getLocalBounds()); }

    private:
        static juce::File paleBackdrop (bool portrait)
        {
            const auto size = visual::getVideoSize (portrait ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape);
            juce::Image image (juce::Image::ARGB, size.width, size.height, true);
            image.clear (image.getBounds(), juce::Colour (0xfff6f2ea));
            auto file = scratch (portrait ? "pale-upright.png" : "pale.png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            juce::PNGImageFormat().writeImageToStream (image, out);
            return file;
        }

        // Real sound through the real analysis: a chord's harmonics over noise.
        static visual::SpectrumLevels spectrumOfAChord()
        {
            std::vector<float> samples ((size_t) visual::spectrumSamplesNeeded);
            juce::Random random (1);

            for (size_t i = 0; i < samples.size(); ++i)
            {
                const auto t = (float) i / 44100.0f;
                auto sample = 0.02f * (random.nextFloat() - 0.5f);

                for (const auto hz : { 55.0f, 220.0f, 277.0f, 330.0f })
                    for (int harmonic = 1; harmonic <= 24; ++harmonic)
                        sample += 0.12f / (float) harmonic * std::sin (juce::MathConstants<float>::twoPi * hz * (float) harmonic * t);

                samples[i] = sample;
            }

            return visual::spectrumAt (samples.data(), (int) samples.size(), 44100.0);
        }

        carve::playground::OverlaySong demo;
        visual::VisualScene scene;
        app::VideoView view;
    };

    carve::playground::Factory overlay (OverlayOptions options)
    {
        return [options] { return std::make_unique<OverlayHarness> (options); };
    }

    carve::playground::Factory video (VideoOptions options)
    {
        return [options] { return std::make_unique<VideoHarness> (options); };
    }
}

CARVE_STORY ("Video", "VideoPanel")
{
    story.add ("Shorts", [] { return std::make_unique<PanelHarness> (true); });
    story.add ("HD", [] { return std::make_unique<PanelHarness> (false); });
}

CARVE_STORY ("Video", "VideoView")
{
    story.add ("Flipbook on clear paper over a backdrop", video ({}));
    story.add ("Backdrop row moved to the top", video ({ .backdropOnTop = true }));
    story.add ("Flipbook on white paper over a backdrop", video ({ .clearPaper = false }));
    story.add ("Upright, as a short video", video ({ .portrait = true }));
    story.add ("Effects, beat by beat", [] { return std::make_unique<EffectSheet> (0.5f, false); });
    story.add ("Effects, over a tempo change", [] { return std::make_unique<EffectSheet> (0.5f, true); });

    using What = OverlayOptions::What;
    story.add ("Piano roll, the singer alone", overlay ({}));
    story.add ("Piano roll, the singer alone, upright", overlay ({ .portrait = true }));
    story.add ("Piano roll, the singer over a pale picture", overlay ({ .pale = true }));
    story.add ("Piano roll, all parts", overlay ({ .what = What::allParts }));
    story.add ("Piano roll, all parts, upright", overlay ({ .what = What::allParts, .portrait = true }));
    story.add ("Spectrum, bars", overlay ({ .what = What::bars }));
    story.add ("Spectrum, mirror, upright", overlay ({ .what = What::mirror, .portrait = true }));
    story.add ("Spectrum, line, over a pale picture", overlay ({ .what = What::line, .pale = true }));
    story.add ("Text", overlay ({ .what = What::words }));
    story.add ("Text, lighter, with an edge and a shadow, over a pale picture", overlay ({ .what = What::words, .pale = true, .isEdged = true }));
    story.add ("Singer, spectrum and text, upright", overlay ({ .what = What::shortVideo, .portrait = true }));
}
