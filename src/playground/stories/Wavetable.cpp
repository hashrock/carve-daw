// The Wavetable synth's editor, over a synth of the playground's own: the
// kernel without the engine (src/devhost/StandaloneWavetable), so the editor
// shows here as it does in the app, tables and all. It plays nothing.

#include "app/WavetableEditor.h"
#include "devhost/StandaloneWavetable.h"
#include "playground/Story.h"

using namespace carve;

namespace
{
    namespace wt = kernels::wt;

    playground::Factory editor (std::function<void (devhost::StandaloneWavetable&)> setUp = {})
    {
        return [setUp]
        {
            auto owner = std::make_unique<playground::Owning<devhost::StandaloneWavetable>>();

            if (setUp)
                setUp (owner->owned);

            owner->setContent (std::make_unique<app::WavetableEditor> (owner->owned.createControls()));
            return owner;
        };
    }
} // namespace

CARVE_STORY ("Generators", "WavetableEditor")
{
    story.add ("Default", editor());

    // Both oscillators on, B on a many-framed table, the sub, a filter, and
    // the matrix in use: most of what the editor draws, at once.
    story.add ("Busy", editor ([] (devhost::StandaloneWavetable& s)
    {
        auto& state = s.getState();
        state.setProperty (wt::ids::oscOn (1), true, nullptr);
        state.setProperty (wt::ids::oscTable (1), 38, nullptr);
        state.setProperty (wt::ids::oscVoices (0), 7, nullptr);
        state.setProperty (wt::ids::oscWarp (0), 3, nullptr);
        state.setProperty (wt::ids::subOn, true, nullptr);
        state.setProperty (wt::ids::filterType, 2, nullptr);
        state.setProperty (wt::ids::modSource (0), (int) wt::srcLfo1, nullptr);
        state.setProperty (wt::ids::modDest (0), (int) wt::dstBPosition, nullptr);
        s.setParameterValue (wt::bPosition, 0.6f);
        s.setParameterValue (wt::cutoff, 900.0f);
        s.setParameterValue (wt::resonance, 0.45f);
        s.setParameterValue (wt::mod1Amount, -0.5f);
    }));
}
