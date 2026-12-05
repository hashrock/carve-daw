#include "Story.h"

namespace carve::playground
{

namespace
{
    struct Registration
    {
        juce::String group, name;
        std::function<void (Story&)> build;
    };

    // A function's static, not a namespace one: registerStory runs from other
    // files' static initialisers, in an order nobody chooses.
    std::vector<Registration>& registrations()
    {
        static std::vector<Registration> all;
        return all;
    }
}

int registerStory (const juce::String& group, const juce::String& name, std::function<void (Story&)> build)
{
    registrations().push_back ({ group, name, std::move (build) });
    return (int) registrations().size() - 1;
}

const std::vector<Story>& allStories()
{
    // Built on first use, after main(): a story's variants may want JUCE up.
    static const std::vector<Story> stories = []
    {
        std::vector<Story> built;

        for (auto& r : registrations())
        {
            Story story;
            story.group = r.group;
            story.name = r.name;
            r.build (story);
            built.push_back (std::move (story));
        }

        std::stable_sort (built.begin(), built.end(), [] (const Story& a, const Story& b)
        {
            return a.group != b.group ? a.group.compareNatural (b.group) < 0
                                      : a.name.compareNatural (b.name) < 0;
        });

        return built;
    }();

    return stories;
}

} // namespace carve::playground
