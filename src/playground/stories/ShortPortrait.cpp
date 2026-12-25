// The page over the export dialog for a short video's character. The seeds
// of the fuzz test are the characters: small squares, but every kind there is.
// CARVE_PORTRAIT_FILE is a real one to look at instead, which cannot be in
// the repository.

#include "app/PortraitSettings.h"
#include "playground/Story.h"
#include "visual/ShortVideo.h"

using namespace carve;

namespace
{
    class Page : public juce::Component
    {
    public:
        Page (juce::Point<int> size, const juce::String& seed)
        {
            auto singer = song.addGenerator ("Singer", model::Generator::utauType, nullptr);
            auto pattern = singer.addPattern ("A", 4.0, nullptr);

            for (int i = 0; i < 4; ++i)
                pattern.addNote (i, 0.9, 60 + 2 * i, 100, nullptr).setLyric (juce::String::fromUTF8 ("ら"), nullptr);

            song.getPlaylist().addClip (singer, pattern, 0.0, nullptr);

            portrait.onChange = [this] { show(); };
            addAndMakeVisible (page);
            setSize (size.x, size.y);

            const auto given = juce::SystemStats::getEnvironmentVariable ("CARVE_PORTRAIT_FILE", {});
            const auto file = given.isNotEmpty() ? juce::File (given) : juce::File (CARVE_SOURCE_ROOT).getChildFile ("fuzz/corpus/portrait/" + seed);
            portrait.look (file, [this, file] (std::vector<visual::PortraitSource> sources) { portrait.add (file, sources.back(), {}); });
        }

        void resized() override   { page.setBounds (getLocalBounds()); }

    private:
        void show()
        {
            page.refresh();

            if (const auto* chosen = portrait.getChosen())
            {
                visual::ShortVideo video;
                video.portrait = portrait.getPictureForVideo ({ 720, 1280 });
                video.portraitSize = chosen->size;
                video.portraitPosition = chosen->position;

                juce::Image frame (juce::Image::RGB, 360, 640, true);
                juce::Graphics g (frame);
                visual::renderFrame (g, frame.getBounds().toFloat(), visual::buildShortVideo (song, video), 0.25, cache);
                page.setFrame (frame);
            }
        }

        model::Song song = model::Song::create ("Short");
        visual::MediaCache cache;
        app::ShortPortrait portrait;
        app::PortraitSettings page { portrait };
    };
}

CARVE_STORY ("Windows", "PortraitSettings")
{
    for (const auto& [name, size] : { std::pair ("Export dialog", juce::Point<int> (400, 698)), std::pair ("iPhone", juce::Point<int> (390, 640)),
                                      std::pair ("Smallest iPhone", juce::Point<int> (320, 480)), std::pair ("iPad", juce::Point<int> (820, 1000)) })
        story.add (name, [size] { return std::make_unique<Page> (size, "layers.zip"); }, 1500);

    story.add ("Pictures (YMM4)", [] { return std::make_unique<Page> (juce::Point<int> (400, 698), "pictures.zip"); }, 1500);
}
