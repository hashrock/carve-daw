#include "EffectSync.h"

#include "EngineIds.h"
#include "InstrumentSync.h"
#include "../plugins/EffectTypes.h"

namespace carve::sync::detail
{

namespace
{
    te::Plugin::Ptr createEffectPlugin (te::Edit& edit, const model::Effect& effect)
    {
        te::Plugin::Ptr plugin;

        if (effect.isExternal())
        {
            if (auto description = effect.getPluginDescription())
                plugin = edit.getPluginCache().createNewPlugin (
                    te::ExternalPlugin::create (edit.engine, *description));
        }
        else if (auto stored = effect.getInternalState(); stored.isValid())
        {
            // Rebuild it from the state we saved, so its parameters come back.
            auto copy = stored.createCopy();
            copy.removeProperty (te::IDs::id, nullptr);   // see captureInternalState
            plugins::migrateEffectState (effect.getType(), copy);
            copy.setProperty (te::IDs::type, plugins::getEngineEffectType (copy[te::IDs::type].toString()), nullptr);
            plugin = edit.getPluginCache().createNewPlugin (copy);
        }
        else
        {
            // The engine's type for it, and how a new one starts: both from
            // the effect's row (see plugins/EffectTypes.h).
            plugin = edit.getPluginCache().createNewPlugin (plugins::getEngineEffectType (effect.getType()), {});

            if (plugin != nullptr)
                plugins::applyInsertedEffectDefaults (effect.getType(), *plugin);
        }

        if (plugin != nullptr)
        {
            plugin->state.setProperty (effectIdProperty, effect.getId(), nullptr);

            if (auto external = dynamic_cast<te::ExternalPlugin*> (plugin.get()))
                restorePluginState (*external, effect.getPluginState());
        }

        return plugin;
    }

    // Puts the effect plugins into the model's order. insertPlugin can't move a
    // plugin that is already in the list, and deleting and re-adding one would
    // close its editor window, so the plugins' own ValueTrees are reordered
    // instead -- which also means the live plugin objects, and everything the
    // user has tweaked on them, are left alone.
    //
    // Only this chain's plugins are moved, and only among the places they
    // already hold: the master's list carries the mastering chain's plugins
    // too, behind the master's own, and ordering one chain must not drag the
    // other's into it.
    void orderEffects (juce::ValueTree ownerState, const std::vector<model::Effect>& effects)
    {
        auto trackState = ownerState;

        juce::StringArray chainIds;

        for (const auto& effect : effects)
            chainIds.add (effect.getId());

        for (size_t position = 0; position < effects.size(); ++position)
        {
            // Recomputed each time: a move shifts everything between.
            juce::Array<int> effectSlots;
            juce::Array<juce::ValueTree> effectTrees;

            for (int i = 0; i < trackState.getNumChildren(); ++i)
            {
                auto child = trackState.getChild (i);

                if (chainIds.contains (child.getProperty (effectIdProperty).toString()))
                {
                    effectSlots.add (i);
                    effectTrees.add (child);
                }
            }

            if ((int) position >= effectSlots.size())
                break;

            const auto wantedId = effects[position].getId();
            int found = -1;

            for (int i = (int) position; i < effectTrees.size(); ++i)
                if (effectTrees[i].getProperty (effectIdProperty).toString() == wantedId)
                    found = i;

            if (found < 0 || found == (int) position)
                continue;

            trackState.moveChild (effectSlots[found], effectSlots[(int) position], nullptr);
        }
    }

    // Copies one live effect plugin's state back into its model node --
    // external plugins as base64, internal ones as their own tree.
    // An internal plugin's state tree as the song should keep it: its own
    // properties, minus what only means something in this session.
    juce::ValueTree captureInternalState (const te::Plugin& plugin)
    {
        // sidechainSourceID is an EditItemID, unique only within this session
        // -- saved as-is it could collide with a different track's id after a
        // reload. The model's own sidechainSource property is the durable
        // form, and the sync rebuilds the live value from it.
        auto captured = plugin.state.createCopy();
        captured.removeProperty (juce::Identifier ("sidechainSourceID"), nullptr);

        // The plugin's own EditItemID likewise: handed back to an Edit that is
        // still alive (the app reuses its Edit across songs), a saved id can
        // name some other live plugin, which is the one the cache would then
        // return in place of building ours. Without it the plugin gets a
        // fresh id, which is all an id is for.
        captured.removeProperty (te::IDs::id, nullptr);

        // Curves are generated from the model's automation lanes; captured
        // as-is they would come back twice, in seconds that a tempo change
        // has already invalidated. Modifier assignments likewise: they name
        // the modifier by its session-local itemID.
        for (int i = captured.getNumChildren(); --i >= 0;)
        {
            const auto child = captured.getChild (i);

            if (child.hasType (juce::Identifier ("AUTOMATIONCURVE"))
                 || child.hasType (juce::Identifier ("MODIFIERASSIGNMENTS")))
                captured.removeChild (i, nullptr);
        }

        return captured;
    }

    // For a comparison with an earlier capture (whether the song has unsaved
    // changes): a parameter that automation or a modulator drives is written
    // into the plugin's tree by playback, which is not the user changing it,
    // and its stored value is overridden on every play anyway.
    juce::ValueTree forComparison (juce::ValueTree captured, te::Plugin& plugin)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter->paramID.isNotEmpty()
                 && (parameter->hasAutomationPoints() || parameter->isAutomationActive()))
                captured.removeProperty (juce::Identifier (parameter->paramID), nullptr);

        return captured;
    }

} // namespace

bool isEffect (const te::Plugin& plugin)  { return sync::isEffectPlugin (plugin); }

te::Plugin* findEffectPlugin (te::PluginList& plugins, const juce::String& effectId)
{
    for (auto plugin : plugins.getPlugins())
        if (getEffectId (*plugin) == effectId)
            return plugin;

    return nullptr;
}

te::Plugin* findEffectPlugin (te::AudioTrack& track, const juce::String& effectId)
{
    return findEffectPlugin (track.pluginList, effectId);
}

// Reconciles one chain against what the model says should be in it. Every
// kind of chain -- a generator's, a return's, the master's -- comes in as
// an EffectChainSite, so none of them can be forgotten by being spelled
// out separately (see EffectChains.h).
//
// keepAlso names effects that are in the same plugin list but belong to
// another chain -- the mastering chain's, seen from the master's -- and
// so are not this chain's to delete.
void syncEffectChain (te::Edit& edit, const sync::EffectChainSite& site,
                      const std::vector<model::Effect>& keepAlso)
{
    auto& plugins = *site.plugins;
    const auto& effects = site.effects;
    const auto& ownerState = site.ownerState;
    const auto insertAt = site.insertAt;

    auto stillWanted = [&effects, &keepAlso] (const juce::String& id)
    {
        for (const auto* list : { &effects, &keepAlso })
            for (const auto& effect : *list)
                if (effect.getId() == id)
                    return true;

        return false;
    };

    // Copy: deleting mutates the list we would be walking.
    for (auto plugin : te::Plugin::Array (plugins.getPlugins()))
        if (isEffect (*plugin) && ! stillWanted (getEffectId (*plugin)))
            plugin->deleteFromParent();

    for (const auto& effect : effects)
    {
        if (findEffectPlugin (plugins, effect.getId()) != nullptr)
            continue;

        if (auto plugin = createEffectPlugin (edit, effect))
            plugins.insertPlugin (plugin, insertAt, nullptr);
    }

    orderEffects (ownerState, effects);

    // A chain that is not heard keeps its plugins, bypassed: out of the
    // graph, but with every knob where the user left it.
    for (const auto& effect : effects)
        if (auto plugin = findEffectPlugin (plugins, effect.getId()))
            if (plugin->isEnabled() != (effect.isEnabled() && site.active))
                plugin->setEnabled (effect.isEnabled() && site.active);
}

void syncEffects (te::Edit& edit, te::AudioTrack& track, const model::Generator& generator)
{
    syncEffectChain (edit, sync::generatorChainSite (generator, track));
}

void syncMasterBus (const model::Song& song, te::Edit& edit)
{
    const auto master = song.getMasterBus();

    // One plugin list, two chains: the master's effects at its head, the
    // mastering chain's behind them. Each leaves the other's plugins
    // alone. (The Edit's master volume is not in the list; tracktion
    // always applies it last, after both.)
    const auto masterSite = sync::masterChainSite (master, edit);
    const auto masteringSite = sync::masteringChainSite (song.getMasteringChain(), edit);

    syncEffectChain (edit, masterSite, masteringSite.effects);
    syncEffectChain (edit, masteringSite, masterSite.effects);

    if (auto volume = edit.getMasterVolumePlugin())
        if (std::abs (volume->getVolumeDb() - master.getVolumeDb()) > 0.01f)
            volume->setVolumeDb (master.getVolumeDb());
}

juce::ValueTree captureInternalState (te::Plugin& plugin, CaptureFor purpose)
{
    auto captured = captureInternalState (plugin);
    return purpose == CaptureFor::comparing ? forComparison (captured, plugin) : captured;
}

void captureEffectState (model::Effect effect, te::Plugin& plugin, CaptureFor purpose)
{
    if (auto external = dynamic_cast<te::ExternalPlugin*> (&plugin))
    {
        if (auto instance = external->getAudioPluginInstance())
        {
            juce::MemoryBlock block;
            instance->getStateInformation (block);
            if (! block.isEmpty())
                effect.setPluginState (block.toBase64Encoding(), nullptr);
        }

        return;
    }

    effect.setInternalState (captureInternalState (plugin, purpose), nullptr);
}

} // namespace carve::sync::detail
