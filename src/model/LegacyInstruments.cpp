#include "LegacyInstruments.h"

namespace carve::model
{

namespace
{
    const juce::Identifier pluginNode ("PLUGIN"), modMatrix ("MODMATRIX"), typeProperty ("type"),
                           modItem ("modItem"), modParam ("modParam"), lfoDestination ("lfoDestination1"),
                           generatorNode ("GENERATOR"), instrumentNode ("INSTRUMENT"), noteNode ("NOTE"),
                           pitchProperty ("pitch");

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

    constexpr const char* drumModelGenerator = "drum-model";
    constexpr const char* acousticDrumsGenerator = "acoustic-drums";
    constexpr int crashChokeNote = 52, crashNote = 49;

    void moveNotes (juce::ValueTree tree)
    {
        for (auto child : tree)
        {
            if (child.hasType (noteNode))
            {
                if ((int) child[pitchProperty] == crashChokeNote)
                    child.setProperty (pitchProperty, crashNote, nullptr);
            }
            else
            {
                moveNotes (child);
            }
        }
    }

    void upgradeDrumModel (juce::ValueTree generator)
    {
        generator.setProperty (typeProperty, acousticDrumsGenerator, nullptr);

        // Its kit settings (INSTRUMENT, the plugin's tree) go: Acoustic Drums
        // reads none of them. A load has no undo history to upset.
        for (int i = generator.getNumChildren(); --i >= 0;)
            if (generator.getChild (i).hasType (instrumentNode))
                generator.removeChild (i, nullptr);

        moveNotes (generator);
    }

    void upgradeIn (juce::ValueTree tree)
    {
        for (int i = 0; i < tree.getNumChildren(); ++i)
        {
            auto child = tree.getChild (i);

            if (child.hasType (generatorNode) && child[typeProperty].toString() == drumModelGenerator)
                upgradeDrumModel (child);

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
