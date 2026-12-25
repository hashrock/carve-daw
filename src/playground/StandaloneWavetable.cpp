#include "StandaloneWavetable.h"

#include "kernels/wavetable/RustWavetableEngine.h"

namespace carve::playground
{

namespace
{
    // One parameter as a knob: its value is the state's property, in its own
    // units, as it is in the plugin.
    class Parameter : public app::KnobParameter
    {
    public:
        Parameter (StandaloneWavetable& s, wt::Param p) : synth (s), param (p), range (wt::getParamRange (p)) {}

        float getNormalisedValue() const override       { return range.convertTo0to1 (synth.getParameterValue (param)); }
        void setNormalisedValue (float v) override      { synth.setParameterValue (param, range.convertFrom0to1 (v)); }
        std::optional<float> getNormalisedDefault() const override  { return range.convertTo0to1 (wt::getParamDef (param).defaultValue); }
        bool isBipolar() const override                 { return range.start < 0.0f && range.end > 0.0f; }

        juce::String getValueText() const override
        {
            return wt::paramValueToText (wt::getParamDef (param).unit, synth.getParameterValue (param));
        }

    private:
        StandaloneWavetable& synth;
        const wt::Param param;
        const juce::NormalisableRange<float> range;
    };

    class Controls : public app::WavetableControls
    {
    public:
        explicit Controls (StandaloneWavetable& s) : synth (s) {}

        bool isAlive() const override  { return true; }

        std::shared_ptr<app::KnobParameter> getParameter (wt::Param p) override  { return std::make_shared<Parameter> (synth, p); }
        float getParameterValue (wt::Param p) const override  { return synth.getParameterValue (p); }
        juce::ValueTree getState() override  { return synth.getState(); }

        std::shared_ptr<const wt::Table> getTable (int osc) const override  { return synth.getTable (osc); }

        bool hasImportedTable (int osc) const override
        {
            return synth.getState().getChildWithName (wt::ids::importedTable (osc)).isValid();
        }

        juce::String importTable (int osc, const juce::File& file) override
        {
            return wt::importTable (synth.getState(), osc, file, nullptr);
        }

        void selectFactoryTable (int osc, int index) override
        {
            wt::selectFactoryTable (synth.getState(), osc, index, nullptr);
        }

        float getLivePosition (int osc) const override  { juce::ignoreUnused (osc); return -1.0f; }

    private:
        StandaloneWavetable& synth;
    };
} // namespace

//==============================================================================
StandaloneWavetable::StandaloneWavetable()
    : state ("PLUGIN")
{
    // As a song names the plugin's state, so a saved one loads there too.
    state.setProperty ("type", "carveWavetable", nullptr);
    state.addListener (this);

    reloadTable (0);
    reloadTable (1);
}

StandaloneWavetable::~StandaloneWavetable()
{
    state.removeListener (this);
}

std::unique_ptr<app::WavetableControls> StandaloneWavetable::createControls()
{
    return std::make_unique<Controls> (*this);
}

float StandaloneWavetable::getParameterValue (wt::Param p) const
{
    const auto& def = wt::getParamDef (p);
    return (float) state.getProperty (def.id, def.defaultValue);
}

void StandaloneWavetable::setParameterValue (wt::Param p, float value)
{
    const auto& def = wt::getParamDef (p);
    state.setProperty (def.id, wt::getParamRange (p).snapToLegalValue (value), nullptr);
}

//==============================================================================
void StandaloneWavetable::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id)
{
    if (v != state)
        return;

    for (int o = 0; o < 2; ++o)
        if (id == wt::ids::oscTable (o))
            reloadTable (o);
}

void StandaloneWavetable::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

void StandaloneWavetable::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int)
{
    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

void StandaloneWavetable::reloadTable (int osc)
{
    tables[(size_t) osc] = wt::rust::loadTable (state, osc).view;
}

} // namespace carve::playground
