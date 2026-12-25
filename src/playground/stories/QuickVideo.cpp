// The window that makes a song's video in a few choices.

#include "OverlaySong.h"
#include "PortraitSeed.h"
#include "app/QuickVideoComponent.h"
#include "playground/Story.h"

using namespace carve;

namespace
{
    struct Options
    {
        juce::Point<int> size { app::QuickVideoComponent::preferredWidth, app::QuickVideoComponent::preferredHeight };
        bool upright = true, portrait = false, picture = false, again = false;
    };

    class Harness : public juce::Component
    {
    public:
        explicit Harness (Options o)
        {
            if (o.again)
                model::putQuickVideo (demo.song, {}, nullptr);

            window = std::make_unique<app::QuickVideoComponent> (demo.song, undo);
            addAndMakeVisible (*window);
            auto choices = window->getChoices();
            choices.shape = o.upright ? model::Song::VideoShape::portrait : model::Song::VideoShape::landscape;
            window->setChoices (choices);

            if (o.picture)
                window->takePicture (makePicture());

            setSize (o.size.x, o.size.y);

            if (o.portrait)
                playground::addPortraitSeed (*portraits, "layers.zip", [safe = juce::Component::SafePointer (this)] (const juce::String& id)
                {
                    if (safe == nullptr)
                        return;

                    auto now = safe->window->getChoices();
                    now.portrait = safe->portraits->find (id)->getReference();
                    safe->window->setChoices (now);
                });
        }

        void resized() override  { window->setBounds (getLocalBounds()); }

    private:
        juce::File makePicture() const
        {
            const auto given = juce::SystemStats::getEnvironmentVariable ("CARVE_PICTURE_FILE", {});

            if (given.isNotEmpty())
                return juce::File (given);

            juce::Image image (juce::Image::RGB, 900, 600, true);
            juce::Graphics g (image);
            g.setGradientFill ({ juce::Colour (0xff5080c0), 0.0f, 0.0f, juce::Colour (0xffe0a070), 0.0f, 600.0f, false });
            g.fillAll();
            g.setColour (juce::Colour (0xfff0e0b0));
            g.fillEllipse (380.0f, 260.0f, 140.0f, 140.0f);
            const auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("carve-playground-sunset.png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            juce::PNGImageFormat().writeImageToStream (image, out);
            return file;
        }

        juce::SharedResourcePointer<app::Portraits> portraits;
        juce::UndoManager undo;
        playground::OverlaySong demo;
        std::unique_ptr<app::QuickVideoComponent> window;
    };

    playground::Factory make (Options o)  { return [o] { return std::make_unique<Harness> (o); }; }
}

CARVE_STORY ("Windows", "QuickVideo")
{
    story.add ("First time", make ({}));
    story.add ("Picture and character", make ({ .portrait = true, .picture = true }), 1500);
    story.add ("Across", make ({ .upright = false, .portrait = true, .picture = true }), 1500);
    story.add ("Again", make ({ .again = true }));
    story.add ("iPhone", make ({ .size = { 390, 700 }, .portrait = true, .picture = true }), 1500);
    story.add ("Smallest iPhone", make ({ .size = { 320, 480 } }));
}
