// The page for one of the app's characters.

#include "PortraitSeed.h"
#include "app/PortraitSettings.h"
#include "playground/Story.h"

using namespace carve;

namespace
{
    class Page : public juce::Component
    {
    public:
        Page (juce::Point<int> size, const juce::String& seed)
        {
            setSize (size.x, size.y);
            playground::addPortraitSeed (*portraits, seed, [safe = juce::Component::SafePointer (this)] (const juce::String& id)
            {
                if (safe == nullptr)
                    return;

                safe->page = std::make_unique<app::PortraitSettings> (id);
                safe->addAndMakeVisible (*safe->page);
                safe->resized();
            });
        }

        void resized() override
        {
            if (page != nullptr)
                page->setBounds (getLocalBounds());
        }

    private:
        juce::SharedResourcePointer<app::Portraits> portraits;
        std::unique_ptr<app::PortraitSettings> page;
    };
}

CARVE_STORY ("Windows", "PortraitSettings")
{
    for (const auto& [name, size] : { std::pair ("Window", juce::Point<int> (400, 600)), std::pair ("iPhone", juce::Point<int> (390, 640)),
                                      std::pair ("Smallest iPhone", juce::Point<int> (320, 480)), std::pair ("iPad", juce::Point<int> (820, 1000)) })
        story.add (name, [size] { return std::make_unique<Page> (size, "layers.zip"); }, 1500);

    story.add ("Pictures (YMM4)", [] { return std::make_unique<Page> (juce::Point<int> (400, 600), "pictures.zip"); }, 1500);
}
