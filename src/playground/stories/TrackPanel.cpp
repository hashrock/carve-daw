// The selected track's strip beside the playlist (app/TrackPanel.h), at the
// panel's size on the Mac and, in a touch build, on the iPad.

#include "app/TrackPanel.h"
#include "playground/Story.h"

using namespace carve;

namespace
{
    struct Setup
    {
        const char* type = model::Generator::synthType;
        const char* name = "Bass";
        int effects = 3;
        int returns = 2;
        bool grouped = false;
        bool heard = true;
        bool across = false;   // the video 16:9
        int height = 540;
    };

    class TrackPanelHarness : public juce::Component
    {
    public:
        explicit TrackPanelHarness (const Setup& setup)
        {
            const char* const types[] = { "4bandEq", "compressor", "reverb" };
            auto track = song.addGenerator (setup.name, setup.type, nullptr);

            for (int i = 0; i < setup.effects; ++i)
                track.getEffectChain().addEffect (types[i % 3], nullptr, nullptr).setEnabled (i % 3 != 2, nullptr);

            for (int i = 0; i < setup.returns; ++i)
                track.setSendGain (song.addReturn ("Return " + juce::String (i + 1), nullptr).getId(), i % 2 == 0 ? -12.0f : 0.0f, nullptr);

            if (setup.grouped)
                track.setGroupId (song.addGroup ("Drums and percussion", nullptr).getId(), nullptr);

            if (setup.across)
                song.setVideoShape (model::Song::VideoShape::landscape, nullptr);

            track.setPan (-0.3f, nullptr);
            panel.setSong (song);
            panel.setGenerator (track.getId());
            addAndMakeVisible (panel);
            setSize (app::forTouch (210, 260), setup.height);

            // The first is thrown away, as from before the track was shown.
            if (setup.heard)
                for (int i = 0; i < 2; ++i)
                    panel.updateMeter ([] (const juce::String&, const void*) { return std::optional (std::pair { 0.6f, 0.4f }); });
        }

        void resized() override  { panel.setBounds (getLocalBounds()); }

    private:
        juce::UndoManager undo;
        model::Song song = model::Song::create ("Playground");
        app::TrackPanel panel { undo };
    };

    carve::playground::Factory panel (Setup setup)
    {
        return [setup] { return std::make_unique<TrackPanelHarness> (setup); };
    }
}

CARVE_STORY ("Song", "TrackPanel")
{
    story.add ("Track", panel ({}));
    story.add ("In a group, long names", panel ({ .name = "Sub bass with sidechain from the kick", .grouped = true }));
    story.add ("Nothing on it", panel ({ .effects = 0, .returns = 0, .heard = false }));
    story.add ("Many effects and sends", panel ({ .effects = 14, .returns = 5 }));
    story.add ("Reference track", panel ({ .type = model::Generator::referenceType, .name = "Reference", .effects = 0 }));
    story.add ("Video track", panel ({ .type = model::Generator::visualSamplerType, .name = "Pictures", .effects = 0, .returns = 0 }));
    story.add ("Video track, HD", panel ({ .type = model::Generator::visualSamplerType, .name = "Pictures", .effects = 0, .returns = 0, .across = true }));
    story.add ("Short", panel ({ .height = 240 }));
}
