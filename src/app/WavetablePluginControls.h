#pragma once

#include "KnobPanel.h"
#include "PresetManager.h"
#include "WavetableControls.h"
#include "plugins/InstrumentTargets.h"

namespace carve::app
{

// The Wavetable editor's controls over the synth in the song: its tree there,
// found by the generator's model id (plugins::WavetableTarget).
class WavetablePluginControls : public WavetableControls
{
public:
    explicit WavetablePluginControls (plugins::PluginRef ref) : synth (std::move (ref)) {}

    bool isAlive() const override  { return synth.isInSong(); }

    std::shared_ptr<KnobParameter> getParameter (kernels::wt::Param p) override
    {
        return std::make_shared<EngineKnobParameter> (synth.getParam (p), [this] { return isAlive(); });
    }

    float getParameterValue (kernels::wt::Param p) const override  { return synth.getParameterPtr ((size_t) p)->getCurrentValue(); }

    // Every setting is an edit of the song, undone as one.
    juce::ValueTree getState() override  { return synth.getEditState(); }
    juce::UndoManager* getUndoManager() override  { return synth.getEditUndoManager(); }

    std::shared_ptr<const kernels::wt::Table> getTable (int osc) const override  { return synth.getTable (osc); }
    bool hasImportedTable (int osc) const override  { return synth.hasImportedTable (osc); }
    juce::String importTable (int osc, const juce::File& file) override  { return synth.importTable (osc, file); }
    void selectFactoryTable (int osc, int index) override  { synth.selectFactoryTable (osc, index); }
    float getLivePosition (int osc) const override  { return synth.getLivePosition (osc); }

    std::unique_ptr<juce::Component> createPresetBar() override
    {
        auto bar = std::make_unique<PresetBar> (synth);
        bar->setSize (0, PresetBar::height);
        return bar;
    }

private:
    plugins::WavetableTarget synth;
};

} // namespace carve::app
