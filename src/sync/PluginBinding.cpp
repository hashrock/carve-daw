#include "PluginBinding.h"

#include "EffectChains.h"
#include "EffectSync.h"
#include "EngineIds.h"
#include "plugins/EffectTypes.h"
#include "plugins/FactoryPresets.h"
#include "plugins/LiveShared.h"
#include "plugins/Parameter.h"

namespace carve::sync
{

namespace
{
    const juce::Identifier pluginStateType ("PLUGIN");
    const juce::Identifier sidechainConnections ("SIDECHAINCONNECTIONS");
    const juce::Identifier sidechainSourceID ("sidechainSourceID");

    // What only the live plugin holds, or what the sync itself sets on it: its
    // id, its type as the engine knows it, its bypass, its window, its chain
    // slot (see presets::isStructuralProperty) and its sidechain wiring.
    bool isShellOnlyProperty (const juce::Identifier& property)
    {
        return plugins::presets::isStructuralProperty (property) || property == sidechainSourceID;
    }

    bool isShellOnlyChild (const juce::Identifier& type)
    {
        return plugins::presets::isStructuralChild (type) || type == sidechainConnections;
    }

    plugins::ModelBound* asBound (te::Plugin* plugin)
    {
        return plugin != nullptr ? dynamic_cast<plugins::ModelBound*> (plugin) : nullptr;
    }

    te::Plugin* findBoundPlugin (te::Edit& edit, const juce::ValueTree& modelState)
    {
        for (auto* plugin : te::getAllPlugins (edit, false))
            if (auto* bound = asBound (plugin); bound != nullptr && bound->getEditState() == modelState)
                return plugin;

        return nullptr;
    }

    // The engine parameters cache their value beside the tree, and a property
    // write does not move the cached one (see presets::replaceSettings).
    void refreshParameters (te::Plugin& plugin)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter != nullptr)
                parameter->updateFromAttachedValue();
    }

    void followProperty (te::Plugin& plugin, const juce::ValueTree& modelState, const juce::Identifier& property)
    {
        if (isShellOnlyProperty (property))
            return;

        auto state = plugin.state;

        if (const auto* value = modelState.getPropertyPointer (property))
        {
            if (! (state[property] == *value) || ! state.hasProperty (property))
                state.setProperty (property, *value, nullptr);
        }
        else if (state.hasProperty (property))
        {
            state.removeProperty (property, nullptr);
        }
    }

    // The model's children into the plugin, each replaced only where it
    // differs: a plugin that reloads something heavy on a child change (a
    // wavetable's tables) reloads only what changed.
    void followChildren (te::Plugin& plugin, const juce::ValueTree& modelState)
    {
        auto state = plugin.state;

        for (int i = state.getNumChildren(); --i >= 0;)
            if (const auto type = state.getChild (i).getType();
                ! isShellOnlyChild (type) && ! modelState.getChildWithName (type).isValid())
                state.removeChild (i, nullptr);

        for (const auto& child : modelState)
        {
            if (isShellOnlyChild (child.getType()))
                continue;

            if (auto mine = state.getChildWithName (child.getType()); mine.isValid())
            {
                if (mine.isEquivalentTo (child))
                    continue;

                state.removeChild (mine, nullptr);
            }

            state.appendChild (child.createCopy(), nullptr);
        }
    }

    // A tree the song keeps for a Carve plugin that the plugin was not built
    // as: an effect stored before a migration renamed its knobs. The song
    // takes the plugin's, once, so the two hold the same names from here on.
    bool storedDiffersFromBuilt (const model::Effect& effect, const juce::ValueTree& stored)
    {
        auto migrated = stored.createCopy();
        plugins::migrateEffectState (effect.getType(), migrated);
        migrated.setProperty (te::IDs::type, plugins::getEngineEffectType (migrated[te::IDs::type].toString()), nullptr);
        return ! migrated.isEquivalentTo (stored);
    }

    void bind (te::Plugin& plugin, juce::ValueTree modelState, juce::UndoManager* um, const juce::String& key)
    {
        if (auto* bound = asBound (&plugin))
            bound->bindModelState (std::move (modelState), um, key);
    }
} // namespace

juce::ValueTree findEnclosingPluginState (const juce::ValueTree& tree)
{
    for (auto node = tree; node.isValid(); node = node.getParent())
    {
        if (! node.hasType (pluginStateType))
            continue;

        // A generator's instrument (INSTRUMENT holder) or an effect's own
        // state; a hosted plugin's PLUGIN under the generator is a chunk.
        if (const auto parent = node.getParent();
            parent.hasType (model::ids::INSTRUMENT) || parent.hasType (model::ids::EFFECT))
            return node;
    }

    return {};
}

bool applyModelPluginState (te::Edit& edit, const juce::ValueTree& modelPluginState,
                            const juce::Identifier* property)
{
    auto* plugin = findBoundPlugin (edit, modelPluginState);

    if (plugin == nullptr)
        return false;

    if (property != nullptr)
        followProperty (*plugin, modelPluginState, *property);
    else
        followChildren (*plugin, modelPluginState);

    refreshParameters (*plugin);
    return true;
}

namespace
{
    // bindPluginStates, or (`bindToo` false) only the trees it writes.
    std::set<juce::String> storeAndBind (const model::Song& song, te::Edit& edit, juce::UndoManager* um, bool bindToo)
    {
        using plugins::LiveShared;
        std::set<juce::String> keys;

        for (auto& site : getEffectChainSites (song, edit))
        {
            for (auto effect : site.effects)
            {
                const auto key = LiveShared::effectKey (effect.getId());
                keys.insert (key);
                auto* plugin = site.findPlugin (effect.getId());

                if (asBound (plugin) == nullptr)
                    continue;

                if (auto stored = effect.getInternalState(); ! stored.isValid() || storedDiffersFromBuilt (effect, stored))
                    effect.setInternalState (detail::captureInternalState (*plugin), nullptr);

                if (bindToo)
                    bind (*plugin, effect.getInternalState(), um, key);
            }
        }

        for (auto generator : song.getSoundingGenerators())
        {
            const auto key = LiveShared::instrumentKey (generator.getId());
            keys.insert (key);

            if (! generator.keepsPluginState())
                continue;

            const char* typeName = findInstrumentPluginType (generator.getType());
            auto* track = findGeneratorTrack (edit, generator.getId());
            auto* plugin = track != nullptr ? findInstrumentPlugin (*track) : nullptr;

            // Only the instrument the generator's type plays: a track not yet
            // rebuilt for a replaced instrument still holds the old one.
            if (asBound (plugin) == nullptr || typeName == nullptr || plugin->getPluginType() != typeName)
                continue;

            // A plugin just made from its defaults: the song keeps its tree from
            // now on, on the end of the generator, as a capture would write it.
            if (! generator.getInternalState (typeName).isValid())
                generator.setInternalState (detail::captureInternalState (*plugin), nullptr);

            if (bindToo)
                bind (*plugin, generator.getInternalState (typeName), um, key);
        }

        return keys;
    }
} // namespace

std::set<juce::String> bindPluginStates (const model::Song& song, te::Edit& edit, juce::UndoManager* um)
{
    return storeAndBind (song, edit, um, true);
}

void storeMissingPluginStates (const model::Song& song, te::Edit& edit)
{
    storeAndBind (song, edit, nullptr, false);
}

} // namespace carve::sync
