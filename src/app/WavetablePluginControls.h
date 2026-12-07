#pragma once

#include "KnobPanel.h"
#include "PresetManager.h"
#include "WavetableControls.h"
#include "plugins/WavetablePlugin.h"

namespace carve::app
{

// The Wavetable editor's controls over the plugin in the song.
class WavetablePluginControls : public WavetableControls
{
public:
    explicit WavetablePluginControls (plugins::WavetablePlugin& synthToEdit) : plugin (synthToEdit) {}

    bool isAlive() const override  { return getSynth() != nullptr; }

    std::shared_ptr<KnobParameter> getParameter (kernels::wt::Param p) override
    {
        return std::make_shared<EngineKnobParameter> (getSynth()->getParam (p), [this] { return isAlive(); });
    }

    float getParameterValue (kernels::wt::Param p) const override  { return getSynth()->getParam (p).getCurrentValue(); }

    juce::ValueTree getState() override  { return getSynth()->state; }

    std::shared_ptr<const kernels::wt::Table> getTable (int osc) const override  { return getSynth()->getTable (osc); }
    bool hasImportedTable (int osc) const override  { return getSynth()->hasImportedTable (osc); }
    juce::String importTable (int osc, const juce::File& file) override  { return getSynth()->importTable (osc, file); }
    void selectFactoryTable (int osc, int index) override  { getSynth()->selectFactoryTable (osc, index); }
    float getLivePosition (int osc) const override  { return getSynth()->getLivePosition (osc); }

    std::unique_ptr<juce::Component> createPresetBar() override
    {
        auto bar = std::make_unique<PresetBar> (*getSynth());
        bar->setSize (0, PresetBar::height);
        return bar;
    }

private:
    plugins::WavetablePlugin* getSynth() const  { return dynamic_cast<plugins::WavetablePlugin*> (plugin.get()); }

    te::SafeSelectable<te::Plugin> plugin;
};

} // namespace carve::app
