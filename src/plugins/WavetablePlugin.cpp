#include "WavetablePlugin.h"

namespace carve::plugins
{

WavetablePlugin::WavetablePlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    auto um = getUndoManager();
    const wt::Choices defaults;

    for (int o = 0; o < 2; ++o)
    {
        const auto i = (size_t) o;
        oscOnValue[o].referTo (state, wt::ids::oscOn (o), um, defaults.oscOn[i]);
        tableValue[o].referTo (state, wt::ids::oscTable (o), um, defaults.table[i]);
        voicesValue[o].referTo (state, wt::ids::oscVoices (o), um, defaults.voices[i]);
        warpValue[o].referTo (state, wt::ids::oscWarp (o), um, defaults.warp[i]);
        lfoShapeValue[o].referTo (state, wt::ids::lfoShape (o), um, defaults.lfoShape[i]);
        lfoSyncValue[o].referTo (state, wt::ids::lfoSync (o), um, defaults.lfoSync[i]);
        lfoRetriggerValue[o].referTo (state, wt::ids::lfoRetrigger (o), um, defaults.lfoRetrigger[i]);
    }

    subOnValue.referTo (state, wt::ids::subOn, um, defaults.subOn);
    subShapeValue.referTo (state, wt::ids::subShape, um, defaults.subShape);
    subOctaveValue.referTo (state, wt::ids::subOctave, um, defaults.subOctave);
    noiseOnValue.referTo (state, wt::ids::noiseOn, um, defaults.noiseOn);
    filterTypeValue.referTo (state, wt::ids::filterType, um, defaults.filterType);
    polyphonyValue.referTo (state, wt::ids::polyphony, um, defaults.polyphony);
    legatoValue.referTo (state, wt::ids::legato, um, defaults.legato);
    bendRangeValue.referTo (state, wt::ids::bendRange, um, defaults.bendRange);

    for (int i = 0; i < wt::numModSlots; ++i)
    {
        modSourceValue[i].referTo (state, wt::ids::modSource (i), um, defaults.modSource[(size_t) i]);
        modDestValue[i].referTo (state, wt::ids::modDest (i), um, defaults.modDest[(size_t) i]);
    }

    publishChoices();
    reloadTable (0);
    reloadTable (1);
}

WavetablePlugin::~WavetablePlugin() = default;

void WavetablePlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    KernelPlugin::restorePluginStateFromValueTree (v);

    for (int o = 0; o < 2; ++o)
        te::copyPropertiesToCachedValues (v, oscOnValue[o], tableValue[o], voicesValue[o], warpValue[o],
                                          lfoShapeValue[o], lfoSyncValue[o], lfoRetriggerValue[o]);

    te::copyPropertiesToCachedValues (v, subOnValue, subShapeValue, subOctaveValue, noiseOnValue, filterTypeValue,
                                      polyphonyValue, legatoValue, bendRangeValue);

    for (int i = 0; i < wt::numModSlots; ++i)
        te::copyPropertiesToCachedValues (v, modSourceValue[i], modDestValue[i]);

    for (int o = 0; o < 2; ++o)
    {
        const auto type = wt::ids::importedTable (o);
        auto mine = state.getChildWithName (type);
        auto theirs = v.getChildWithName (type);

        if (mine.isValid())
            state.removeChild (mine, nullptr);

        if (theirs.isValid())
            state.appendChild (theirs.createCopy(), nullptr);
    }

    publishChoices();
    reloadTable (0);
    reloadTable (1);
}

//==============================================================================
void WavetablePlugin::publishChoices()
{
    // Straight from the tree: the CachedValues may not have heard yet.
    getShared().choices.publish (std::make_shared<const wt::Choices> (wt::readChoices (state)));
}

bool WavetablePlugin::isChoice (const juce::Identifier& id) const
{
    for (int o = 0; o < 2; ++o)
        if (id == wt::ids::oscOn (o) || id == wt::ids::oscTable (o) || id == wt::ids::oscVoices (o)
            || id == wt::ids::oscWarp (o) || id == wt::ids::lfoShape (o) || id == wt::ids::lfoSync (o)
            || id == wt::ids::lfoRetrigger (o))
            return true;

    for (int i = 0; i < wt::numModSlots; ++i)
        if (id == wt::ids::modSource (i) || id == wt::ids::modDest (i))
            return true;

    return id == wt::ids::subOn || id == wt::ids::subShape || id == wt::ids::subOctave || id == wt::ids::noiseOn
        || id == wt::ids::filterType || id == wt::ids::polyphony || id == wt::ids::legato || id == wt::ids::bendRange;
}

void WavetablePlugin::reloadTable (int osc)
{
    // Straight from the tree: the CachedValues may not have heard yet.
    auto& exchange = getShared().tables[(size_t) (osc & 1)];

   #ifdef CARVE_RUST_WAVETABLE
    // Only carve-core builds the table; the editor gets a view of its frames,
    // so no table is built or held twice.
    auto loaded = wt::rust::loadTable (state, osc);

    if (loaded.synth != exchange.get())
    {
        exchange.publish (std::move (loaded.synth));
        tableViews[(size_t) (osc & 1)] = std::move (loaded.view);
    }
   #else
    auto table = wt::loadTable (state, osc);

    if (table != exchange.get())
        exchange.publish (std::move (table));
   #endif
}

std::shared_ptr<const wt::Table> WavetablePlugin::getTable (int osc) const
{
   #ifdef CARVE_RUST_WAVETABLE
    return tableViews[(size_t) (osc & 1)];
   #else
    return getShared().tables[(size_t) (osc & 1)].get();
   #endif
}

// Both are edits of the synth's tree in the song (one undo step each), which
// this plugin then follows: its tree, and so its table, changes with the song's.
void WavetablePlugin::selectFactoryTable (int osc, int index)
{
    beginSettingStep ("Wavetable");
    auto target = getEditState();
    wt::selectFactoryTable (target, osc, index, getEditUndoManager());
    reloadTable (osc);
}

juce::String WavetablePlugin::importTable (int osc, const juce::File& file)
{
    beginSettingStep ("Wavetable");
    auto target = getEditState();
    auto error = wt::importTable (target, osc, file, getEditUndoManager());
    reloadTable (osc);
    return error;
}

void WavetablePlugin::valueTreePropertyChanged (juce::ValueTree& v, const juce::Identifier& id)
{
    KernelPlugin::valueTreePropertyChanged (v, id);

    if (v == state && isChoice (id))
    {
        publishChoices();

        for (int o = 0; o < 2; ++o)
            if (id == wt::ids::oscTable (o))
                reloadTable (o);
    }
}

void WavetablePlugin::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    KernelPlugin::valueTreeChildAdded (parent, child);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

void WavetablePlugin::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int index)
{
    KernelPlugin::valueTreeChildRemoved (parent, child, index);

    if (parent == state)
        for (int o = 0; o < 2; ++o)
            if (child.hasType (wt::ids::importedTable (o)))
                reloadTable (o);
}

} // namespace carve::plugins
