// The settings of a visual row's clip: one panel for every kind of row, which
// shows the controls of the kind selected. Those of the kind before must go,
// all of each: a knob's value once stayed behind, and was drawn over the
// knob now in its place.

#include <catch2/catch_test_macros.hpp>

#include "app/VisualClipPanel.h"

using namespace carve;

namespace
{
struct Clips
{
    struct Kind
    {
        const char* type;
        model::VisualContent content;
        int knobs;
    };

    static constexpr Kind kinds[] {
        { model::Generator::visualTextType, model::VisualContent::text, 4 },
        { model::Generator::visualPortraitType, model::VisualContent::portrait, 4 },
        { model::Generator::visualColourType, model::VisualContent::colour, 2 },
        { model::Generator::visualSamplerType, model::VisualContent::pictures, 2 }
    };

    void select (const Kind& kind)
    {
        auto row = song.addGenerator ("Row", kind.type, nullptr);
        const auto clip = song.getPlaylist().addVisualClip (row, {}, 0.0, 4.0, nullptr);
        panel.setLook (model::VisualLook (clip.state), kind.content, song, { 0.0, 4.0 });
        panel.setSize (panel.getWidth(), panel.getPreferredHeight (panel.getWidth()));
    }

    std::vector<juce::Component*> shown() const
    {
        std::vector<juce::Component*> found;

        for (auto* child : panel.getChildren())
            if (child->isVisible() && ! child->getBounds().isEmpty())
                found.push_back (child);

        return found;
    }

    int percentagesShown() const
    {
        int count = 0;

        for (auto* child : shown())
            if (auto* label = dynamic_cast<juce::Label*> (child); label != nullptr && label->getText().endsWith (" %"))
                ++count;

        return count;
    }

    model::Song song = model::Song::create ("Kinds");
    visual::MediaCache cache;
    app::VisualClipPanel panel { cache };
};
}

TEST_CASE ("A visual clip's settings leave nothing of the kind selected before", "[visual-clip-panel]")
{
    // The Mac's side panel, and a phone's width.
    for (const auto width : { 220, 375 })
        for (const auto& before : Clips::kinds)
            for (const auto& after : Clips::kinds)
            {
                INFO (before.type << ", then " << after.type << ", " << width << " wide");
                Clips c;
                c.panel.setSize (width, 600);

                // Every knob has had a value by now.
                for (const auto& kind : Clips::kinds)
                    c.select (kind);

                c.select (before);
                c.select (after);
                CHECK (c.percentagesShown() == after.knobs);

                const auto shown = c.shown();

                for (size_t i = 0; i < shown.size(); ++i)
                    for (size_t j = i + 1; j < shown.size(); ++j)
                    {
                        INFO (shown[i]->getBounds().toString() << " and " << shown[j]->getBounds().toString());
                        CHECK_FALSE (shown[i]->getBounds().intersects (shown[j]->getBounds()));
                    }
            }
}

TEST_CASE ("A visual clip's knobs show no value with no clip selected", "[visual-clip-panel]")
{
    Clips c;
    c.panel.setSize (220, 600);

    for (const auto& kind : Clips::kinds)
    {
        INFO (kind.type);
        c.select (kind);
        c.panel.setLook (std::nullopt, kind.content);
        CHECK (c.percentagesShown() == 0);
    }
}
