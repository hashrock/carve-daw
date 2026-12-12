#include "LegacyInstruments.h"

namespace carve::model
{

namespace
{
    const juce::Identifier pluginNode ("PLUGIN"), modMatrix ("MODMATRIX"), typeProperty ("type"),
                           modItem ("modItem"), modParam ("modParam"), lfoDestination ("lfoDestination1");

    constexpr const char* fourOscType = "4osc";
    constexpr const char* slateType = "carveSlate";

    // Slate's LFO targets (kernels/slate: LfoTarget), from the 4OSC parameter
    // LFO 1 drove. Slate's panel only ever routed it to these.
    int lfoTargetFor (const juce::String& parameter)
    {
        if (parameter.startsWith ("fineTune") || parameter.startsWith ("tune"))
            return 1;
        if (parameter == "filterFreq")
            return 2;
        if (parameter.startsWith ("pulseWidth"))
            return 3;
        return 0;
    }

    void upgradeIn (juce::ValueTree tree)
    {
        for (int i = 0; i < tree.getNumChildren(); ++i)
        {
            auto child = tree.getChild (i);

            if (child.hasType (pluginNode) && child[typeProperty].toString() == fourOscType)
                child.copyPropertiesAndChildrenFrom (upgradeLegacyInstrumentState (child), nullptr);
            else
                upgradeIn (child);
        }
    }
} // namespace

juce::ValueTree upgradeLegacyInstrumentState (const juce::ValueTree& plugin)
{
    if (! plugin.hasType (pluginNode) || plugin[typeProperty].toString() != fourOscType)
        return plugin;

    auto upgraded = plugin.createCopy();
    upgraded.setProperty (typeProperty, slateType, nullptr);

    int target = 0;
    if (auto matrix = upgraded.getChildWithName (modMatrix); matrix.isValid())
    {
        for (const auto& item : matrix)
            if (item[modItem].toString() == "lfo1")
                if (const auto t = lfoTargetFor (item[modParam].toString()); t != 0)
                {
                    target = t;
                    break;
                }

        upgraded.removeChild (matrix, nullptr);
    }

    upgraded.setProperty (lfoDestination, target, nullptr);
    return upgraded;
}

void upgradeLegacyInstruments (juce::ValueTree song)
{
    upgradeIn (song);
}

} // namespace carve::model
