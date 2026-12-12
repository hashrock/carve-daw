// The Ducker's effect window, as EffectParameterWindow lays it out under the
// preset bar: the trigger picker, the curve (DuckerGraph), and a slider per
// parameter. The parameters are the playground's stand-ins, set up with the
// plugin's own ranges and defaults (src/kernels/ducker/Ducker.cpp).

#include "app/DuckerGraph.h"
#include "app/ParameterRows.h"
#include "playground/Story.h"

using namespace carve;
using namespace carve::app;

namespace
{
    struct DuckerOptions
    {
        float depth = 80.0f, attack = 3.0f, hold = 0.0f, release = 200.0f, sync = 0.0f, curve = 0.0f;
        juce::String trigger = "Kick";
        double secondsSinceTrigger = -1.0;   // a dot on the curve, as while playing
        double bpm = 150.0;
    };

    class DuckerWindowHarness : public juce::Component
    {
    public:
        explicit DuckerWindowHarness (DuckerOptions o)
        {
            auto param = [this] (const char* id, juce::NormalisableRange<float> range, float value, float defaultValue,
                                 const char* unit)
            {
                parameters.push_back (new te::AutomatableParameter (id, range, value, defaultValue, unit));
                return parameters.back();
            };

            DuckerGraph::Source source;
            source.depth = param ("depth", { 0.0f, 100.0f }, o.depth, 80.0f, "%");
            source.attack = param ("attack", { 0.5f, 50.0f, 0.0f, 0.5f }, o.attack, 3.0f, "ms");
            source.hold = param ("hold", { 0.0f, 250.0f, 0.0f, 0.5f }, o.hold, 0.0f, "ms");
            source.release = param ("release", { 10.0f, 1000.0f, 0.0f, 0.4f }, o.release, 200.0f, "ms");
            source.sync = param ("sync", { 0.0f, (float) (plugins::ducker::numReleaseDivisions - 1), 1.0f }, o.sync, 0.0f, "");
            source.curve = param ("curve", { -1.0f, 1.0f }, o.curve, 0.0f, "");

            // As the plugin formats them (kernels/ducker/Ducker.cpp).
            auto ms = [] (float v) { return juce::String (v, v < 10.0f ? 1 : 0) + " ms"; };
            source.depth->valueToString = [] (float v) { return juce::String (juce::roundToInt (v)) + "%"; };
            source.attack->valueToString = ms;
            source.hold->valueToString = ms;
            source.release->valueToString = ms;
            source.curve->valueToString = [] (float v) { return juce::String (v, 2); };
            source.sync->valueToString = [] (float v)
            {
                const auto index = plugins::ducker::clampSync (juce::roundToInt (v));
                return index == 0 ? TRANS ("Off") : juce::String (plugins::ducker::releaseDivisions[index].name);
            };
            source.triggerName = [name = o.trigger] { return name; };
            source.secondsSinceTrigger = [age = o.secondsSinceTrigger] { return age; };
            source.secondsPerBeat = [bpm = o.bpm] { return 60.0 / bpm; };

            const char* const names[] = { "Depth", "Attack", "Hold", "Release", "Sync", "Curve" };

            for (size_t i = 0; i < parameters.size(); ++i)
            {
                rows.push_back (std::make_unique<ParameterSliderRow> (*parameters[i], names[i], [] { return true; }));
                addAndMakeVisible (*rows.back());
            }

            graph = std::make_unique<DuckerGraph> (std::move (source));
            addAndMakeVisible (*graph);

            // The picker as MixerComponent::makeDuckerTriggerPicker fills it.
            trigger.addItem (TRANS ("Trigger: none (no ducking)"), 1);
            trigger.addItem (TRANS ("Trigger: ") + "Kick", 2);
            trigger.addItem (TRANS ("Trigger: ") + "Kick 2 (break)", 3);
            trigger.setSelectedId (o.trigger.isEmpty() ? 1 : 2, juce::dontSendNotification);
            addAndMakeVisible (trigger);

            setSize (320, 28 + DuckerGraph::preferredHeight + (int) rows.size() * EditorRow::height);
        }

        void paint (juce::Graphics& g) override  { g.fillAll (juce::Colour (0xff232327)); }

        void resized() override
        {
            auto area = getLocalBounds();
            trigger.setBounds (area.removeFromTop (28).reduced (6, 3));
            graph->setBounds (area.removeFromTop (DuckerGraph::preferredHeight));

            for (auto& row : rows)
                row->setBounds (area.removeFromTop (EditorRow::height));
        }

    private:
        std::vector<te::AutomatableParameter::Ptr> parameters;
        std::vector<std::unique_ptr<ParameterSliderRow>> rows;
        std::unique_ptr<DuckerGraph> graph;
        juce::ComboBox trigger;
    };

    auto duckerWindow (DuckerOptions o)
    {
        return [o] { return std::make_unique<DuckerWindowHarness> (o); };
    }
}

CARVE_STORY ("Effects", "Ducker")
{
    story.add ("Classic pump (playing)", duckerWindow ({ .secondsSinceTrigger = 0.09 }));
    story.add ("Synced 1/4, slow swell", duckerWindow ({ .depth = 90.0f, .attack = 2.0f, .hold = 10.0f,
                                                         .sync = 5.0f, .curve = 0.5f }));
    story.add ("Hardcore: hold, steep", duckerWindow ({ .depth = 100.0f, .attack = 1.0f, .hold = 30.0f,
                                                        .release = 120.0f, .curve = 0.6f, .bpm = 190.0 }));
    story.add ("Gentle, springs back", duckerWindow ({ .depth = 40.0f, .attack = 10.0f, .release = 300.0f,
                                                       .curve = -0.4f }));
    story.add ("No trigger (passes through)", duckerWindow ({ .trigger = {} }));
}
