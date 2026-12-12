// The sample browser: the app's own places above the favourites, and the
// folder being looked at below.
//
// Everything it shows is made here, under the temp folder, so the shots are
// the same on any machine: the places are this story's folders (named as the
// app names its own, see SampleBrowser::appPlaces), and the settings file the
// browser keeps is deleted before each variant so no favourite from the last
// one is left over. The iPad's third place, On My iPad, is in the iPad
// variant; a touch build (-DCARVE_FORCE_TOUCH_UI=ON) shows it at a finger's
// size.

#include "app/AppSettings.h"
#include "app/SampleBrowser.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    struct Fixture
    {
        juce::File root = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getChildFile ("carve-playground-browser");

        juce::File content = root.getChildFile ("Content"),
                   library = root.getChildFile ("Sound Library"),
                   documents = root.getChildFile ("Documents"),
                   samples = root.getChildFile ("Samples"),
                   loops = root.getChildFile ("Loops");

        Fixture()
        {
            root.deleteRecursively();

            content.getChildFile ("Drums").createDirectory();
            library.getChildFile ("Lo-Fi Kit").createDirectory();
            library.getChildFile ("Field Recordings").createDirectory();
            documents.getChildFile ("From AirDrop").createDirectory();
            loops.createDirectory();

            samples.getChildFile ("One-shots").createDirectory();

            // Listed by extension, so an empty file is enough for a sound.
            for (auto name : { "Kick 01.wav", "Snare 02.wav", "Hat Loop 120.aiff", "Vox Chop.wav" })
                samples.getChildFile (name).create();

            writePicture (samples.getChildFile ("Sunset.png"), juce::Colour (0xffe08a3c), juce::Colour (0xff35608a));
            writePicture (samples.getChildFile ("Neon.png"), juce::Colour (0xff3cd0e0), juce::Colour (0xff8a35a0));
        }

        static void writePicture (const juce::File& file, juce::Colour top, juce::Colour bottom)
        {
            juce::Image image (juce::Image::RGB, 160, 90, true);
            juce::Graphics g (image);
            g.setGradientFill ({ top, 0.0f, 0.0f, bottom, 0.0f, 90.0f, false });
            g.fillAll();

            juce::FileOutputStream out (file);
            out.setPosition (0);
            out.truncate();
            juce::PNGImageFormat().writeImageToStream (image, out);
        }

        std::vector<browserplaces::Place> places (bool iPad) const
        {
            std::vector<browserplaces::Place> result {
                { content, TRANS ("Factory Content"), true },
                { library, TRANS ("Sound Library"), true },
            };

            if (iPad)
                result.push_back ({ documents, TRANS ("On My iPad"), true });

            return result;
        }
    };

    struct Setup
    {
        bool iPad = false;
        bool favourites = true;
        bool inPlace = false;   // looking at one of the places rather than a favourite
        int height = 560;
    };

    std::function<std::unique_ptr<juce::Component>()> browser (Setup setup)
    {
        return [setup]
        {
            const Fixture fixture;

            // A clean settings file: no favourites, folder or preview state
            // carried over from the variant before.
            carve::app::AppSettings::getFolder().getChildFile ("browser.settings").deleteFile();

            // A device manager that never opens a device: the preview player
            // hangs its callback on it and is never called.
            using Holder = carve::playground::Owning<juce::AudioDeviceManager>;
            auto holder = std::make_unique<Holder>();
            auto content = std::make_unique<SampleBrowser> (holder->owned);

            content->setPlaces (fixture.places (setup.iPad));

            if (setup.favourites)
            {
                content->addFavourite (fixture.samples);
                content->addFavourite (fixture.loops);
            }

            content->setFolder (setup.inPlace ? fixture.content : fixture.samples);
            content->setSize (SampleBrowser::preferredWidth, setup.height);
            holder->setContent (std::move (content));
            return holder;
        };
    }
}

CARVE_STORY ("Parts", "SampleBrowser")
{
    story.add ("Places and favourites", browser ({}));
    story.add ("In a place", browser ({ .inPlace = true }));
    story.add ("No favourites yet", browser ({ .favourites = false }));
    story.add ("iPad places", browser ({ .iPad = true, .height = 700 }));
}
