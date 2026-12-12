#include "ModelInstances.h"

#include "CoreSong.h"
#include "EditSync.h"
#include "EngineIds.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/MasterAnalyzerKernel.h"
#include "plugins/ReferencePlayerKernel.h"
#include "plugins/UtauPlugin.h"
#include "plugins/VocalModelPlugin.h"

namespace carve::sync
{

//==============================================================================
namespace
{
    // A tree for a plugin the song keeps no settings for: what a new one of
    // its type starts as (InstrumentSync makes those from nothing too).
    juce::ValueTree defaultPluginState (const juce::String& type)
    {
        juce::ValueTree state (te::IDs::PLUGIN);
        state.setProperty (te::IDs::type, type, nullptr);
        return state;
    }
}

ModelInstances::ModelInstances (const model::Song& songToPlay, te::Edit* singers)
    : song (songToPlay), singerEdit (singers)
{
    forEachEffect (song, [this] (model::Effect e) { effects[e.getId()] = e.state; });
}

CorePluginRef ModelInstances::instrument (const juce::String& generatorId)
{
    using plugins::LiveShared;
    const auto generator = song.findGenerator (generatorId);
    if (! generator)
        return {};

    CorePluginRef ref;
    ref.key = LiveShared::instrumentKey (generatorId);

    // An external plugin: the instance the sync keeps for it.
    if ((ref.hosted = LiveShared::findObject<plugins::HostedInstance> (ref.key)) != nullptr)
        return ref;

    const char* type = findInstrumentPluginType (generator->getType());
    if (type == nullptr)
        return {};

    if (generator->keepsPluginState())
        ref.state = generator->getInternalState (type);

    if (! ref.state.isValid())
    {
        ref.state = defaultPluginState (type);
        ref.madeUp = true;
    }
    return ref;
}

CorePluginRef ModelInstances::effect (const juce::String&, const juce::String& effectId)
{
    using plugins::LiveShared;

    // The app's monitors at the master's end (Listening::monitors): not the
    // song's, and with nothing to set.
    for (const auto& [id, type] : { std::pair { referencePlayerEffectId, plugins::ReferencePlayerKernel::info.xmlTypeName },
                                    std::pair { masterAnalyzerEffectId, plugins::MasterAnalyzerKernel::info.xmlTypeName } })
        if (effectId == id)
        {
            CorePluginRef ref;
            ref.key = LiveShared::effectKey (effectId);
            ref.state = defaultPluginState (type);
            ref.madeUp = true;
            return ref;
        }

    const auto found = effects.find (effectId);
    if (found == effects.end())
        return {};
    const auto effect = std::optional<model::Effect> (model::Effect (found->second));

    CorePluginRef ref;
    ref.key = LiveShared::effectKey (effectId);

    // An external plugin: the instance the sync keeps for it.
    if ((ref.hosted = LiveShared::findObject<plugins::HostedInstance> (ref.key)) != nullptr)
        return ref;

    // The effect's tree in the song, as EffectSync builds the plugin from
    // it: one stored before a migration renamed its knobs is read migrated
    // (the sync writes it back so once it binds the plugin), one not stored
    // yet is the type's defaults.
    const auto engineType = plugins::getEngineEffectType (effect->getType());
    if (auto stored = effect->getInternalState(); stored.isValid())
    {
        auto migrated = stored.createCopy();
        plugins::migrateEffectState (effect->getType(), migrated);
        migrated.setProperty (te::IDs::type, plugins::getEngineEffectType (migrated[te::IDs::type].toString()), nullptr);
        if (migrated.isEquivalentTo (stored))
            ref.state = stored;
        else
        {
            ref.state = migrated;
            ref.madeUp = true;
        }
    }
    else
    {
        ref.state = defaultPluginState (engineType);
        ref.madeUp = true;
    }
    return ref;
}

te::Plugin* ModelInstances::singer (const juce::String& generatorId)
{
    if (singerEdit == nullptr)
        return nullptr;
    auto* track = findGeneratorTrack (*singerEdit, generatorId);
    auto* plugin = track != nullptr ? findInstrumentPlugin (*track) : nullptr;
    return dynamic_cast<plugins::UtauPlugin*> (plugin) != nullptr || dynamic_cast<plugins::VocalModelPlugin*> (plugin) != nullptr
               ? plugin : nullptr;
}

//==============================================================================
std::vector<AutomatableParameter> automatableParametersOf (const model::Song& song, const model::Generator& generator,
                                                           const juce::String& instrumentSuffix)
{
    std::vector<AutomatableParameter> result;
    ModelInstances instances (song);

    auto add = [&result] (const CorePluginRef& ref, const juce::String& target, const juce::String& suffix)
    {
        if (ref.hosted != nullptr)
        {
            for (const auto& p : ref.hosted->getParameters())
                result.push_back ({ target, p.id, p.name + suffix, 0.0f, 1.0f,
                                    p.parameter != nullptr ? p.parameter->getValue() : 0.0f });
            return;
        }

        for (const auto& p : plugins::corePluginParameters (ref.state[te::IDs::type].toString()))
        {
            const auto* stored = ref.state.getPropertyPointer (juce::Identifier (p.property));
            result.push_back ({ target, p.id, TRANS (p.name) + suffix, p.start, p.end,
                                stored != nullptr ? static_cast<float> (*stored) : p.defaultValue });
        }
    };

    add (instances.instrument (generator.getId()), model::AutomationLane::instrumentTarget, instrumentSuffix);

    for (const auto& effect : generator.getEffectChain().getEffects())
    {
        const auto ref = instances.effect (generator.getId(), effect.getId());
        juce::String shortName;
        if (ref.hosted != nullptr)
            shortName = ref.hosted->getDescription().name;
        else if (const auto* info = plugins::corePluginInfo (ref.state[te::IDs::type].toString()))
            shortName = info->shortName;
        add (ref, effect.getId(), " (" + shortName + ")");
    }

    return result;
}

} // namespace carve::sync
