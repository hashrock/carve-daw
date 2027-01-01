#include "ModelInstances.h"

#include "CoreSong.h"
#include "SongPlugins.h"
#include "InstrumentTypes.h"
#include "plugins/CorePlugin.h"
#include "plugins/EffectTypes.h"
#include "plugins/HostedInstance.h"
#include "plugins/LiveShared.h"
#include "plugins/MasterAnalyzerKernel.h"
#include "plugins/ReferencePlayerKernel.h"
#include "plugins/UtauSinger.h"
#include "plugins/VocalModelSinger.h"

namespace carve::sync
{

//==============================================================================
namespace
{
    // A tree for a plugin the song keeps no settings for: what a new one of
    // its type starts as.
    juce::ValueTree defaultPluginState (const juce::String& type)
    {
        juce::ValueTree state (model::ids::PLUGIN);
        state.setProperty (model::ids::type, type, nullptr);
        return state;
    }
}

juce::ValueTree newInstrumentState (const juce::String& type)
{
    auto state = defaultPluginState (type);
    for (const auto& row : getInstrumentPlugins())
        if (type == row.pluginType && row.writeNewState != nullptr)
        {
            row.writeNewState (state);
            break;
        }
    return state;
}

ModelInstances::ModelInstances (const model::Song& songToPlay)
    : song (songToPlay)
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
        ref.state = newInstrumentState (type);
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

    // The effect's tree in the song, as the plugin is built from it: one stored before a migration renamed its knobs is read migrated
    // (the sync writes it back so once it binds the plugin), one not stored
    // yet is the type's defaults.
    if (auto stored = effect->getInternalState(); stored.isValid())
    {
        auto migrated = stored.createCopy();
        plugins::migrateEffectState (effect->getType(), migrated);
        migrated.setProperty (model::ids::type, plugins::getEngineEffectType (migrated[model::ids::type].toString()), nullptr);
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
        ref.state = plugins::newEffectState (effect->getType());
        ref.madeUp = true;
    }
    return ref;
}

void storeMadeUpPluginStates (const model::Song& song)
{
    ModelInstances instances (song);

    // Only Carve's: an external plugin keeps its own chunk, stored on a save.
    forEachEffect (song, [&instances] (model::Effect effect)
    {
        if (plugins::findEffectDescriptor (effect.getType()) == nullptr)
            return;
        if (const auto ref = instances.effect ({}, effect.getId()); ref.hosted == nullptr && ref.madeUp && ref.state.isValid())
            effect.setInternalState (ref.state.createCopy(), nullptr);
    });

    for (auto generator : song.getSoundingGenerators())
    {
        const char* type = findInstrumentPluginType (generator.getType());
        if (type == nullptr || ! generator.keepsPluginState() || generator.getInternalState (type).isValid())
            continue;
        if (const auto ref = instances.instrument (generator.getId()); ref.hosted == nullptr && ref.state.isValid())
            generator.setInternalState (ref.state.createCopy(), nullptr);
    }
}

CoreInstances::Singer ModelInstances::singer (const juce::String& generatorId)
{
    using plugins::LiveShared;
    const auto generator = song.findGenerator (generatorId);
    if (! generator)
        return {};

    const auto key = LiveShared::instrumentKey (generatorId);
    switch (findNoteContent (generator->getType()))
    {
        case NoteContent::voicebankTriggers:
        {
            auto singer = plugins::UtauSinger::forKey (key);
            singer->setVoicebank (generator->getVoicebankFolder());
            singer->setVoiceStyle (generator->getVoiceStyle());
            singer->setVoiceColour (generator->getVoiceColour());
            return { singer.get(), nullptr };
        }
        case NoteContent::modelledTriggers:
        {
            auto singer = plugins::VocalModelSinger::forKey (key);
            if (const char* type = findInstrumentPluginType (generator->getType()))
                singer->setState (generator->getInternalState (type));
            singer->setEnglish (singsEnglish (generator->getType()));
            return { nullptr, singer.get() };
        }
        case NoteContent::notes:
        case NoteContent::breakTriggers:
        case NoteContent::bassTriggers:
            break;
    }
    return {};
}

//==============================================================================
namespace
{
    void addParameters (std::vector<AutomatableParameter>& result, const CorePluginRef& ref,
                        const juce::String& target, const juce::String& suffix,
                        const model::Generator* generator = nullptr)
    {
        if (ref.hosted != nullptr)
        {
            for (const auto& p : ref.hosted->getParameters())
                result.push_back ({ target, p.id, p.name + suffix, 0.0f, 1.0f,
                                    p.parameter != nullptr ? p.parameter->getValue() : 0.0f });
            return;
        }

        const auto type = ref.state[model::ids::type].toString();
        const auto parameters = plugins::corePluginParameters (type);
        for (size_t i = 0; i < parameters.size(); ++i)
        {
            const auto& p = parameters[i];
            auto offered = plugins::offeredParameter (type, ref.key, i);

            // One the plugin has no name for now, but that a curve drives (an
            // SFZ player given another file): still listed, so the curve can
            // be found and taken out.
            if (! offered && generator != nullptr && generator->findAutomationLane (target, p.id).has_value())
                offered = plugins::OfferedParameter { TRANS (p.name), juce::jmax (p.start, p.defaultValue) };
            if (! offered)
                continue;

            const auto* stored = ref.state.getPropertyPointer (juce::Identifier (p.property));
            result.push_back ({ target, p.id, offered->name + suffix, p.start, p.end,
                                stored != nullptr ? static_cast<float> (*stored) : offered->defaultValue,
                                p.reversed });
        }
    }

    juce::String shortNameOf (const CorePluginRef& ref)
    {
        if (ref.hosted != nullptr)
            return ref.hosted->getDescription().name;
        if (const auto* info = plugins::corePluginInfo (ref.state[model::ids::type].toString()))
            return info->shortName;
        return {};
    }
} // namespace

std::vector<AutomatableParameter> automatableParametersOf (const model::Song& song, const model::Generator& generator,
                                                           const juce::String& instrumentSuffix)
{
    std::vector<AutomatableParameter> result;
    ModelInstances instances (song);

    addParameters (result, instances.instrument (generator.getId()), model::AutomationLane::instrumentTarget, instrumentSuffix,
                   &generator);

    for (const auto& effect : generator.getEffectChain().getEffects())
    {
        const auto ref = instances.effect (generator.getId(), effect.getId());
        addParameters (result, ref, effect.getId(), " (" + shortNameOf (ref) + ")");
    }

    return result;
}

std::vector<AutomatableParameter> effectParametersOf (const model::Song& song, const model::Effect& effect)
{
    std::vector<AutomatableParameter> result;
    ModelInstances instances (song);
    addParameters (result, instances.effect ({}, effect.getId()), effect.getId(), {});
    return result;
}

juce::String effectShortName (const model::Song& song, const model::Effect& effect)
{
    ModelInstances instances (song);
    return shortNameOf (instances.effect ({}, effect.getId()));
}

void setEffectParameter (const model::Song& song, model::Effect effect, const juce::String& paramId, float value)
{
    ModelInstances instances (song);
    const auto ref = instances.effect ({}, effect.getId());

    if (ref.hosted != nullptr)
    {
        for (const auto& p : ref.hosted->getParameters())
            if (p.id == paramId && p.parameter != nullptr)
                p.parameter->setValueNotifyingHost (value);
        return;
    }

    if (! ref.state.isValid())
        return;
    if (ref.madeUp)
        effect.setInternalState (ref.state, nullptr);
    auto stored = effect.getInternalState();

    for (const auto& p : plugins::corePluginParameters (stored[model::ids::type].toString()))
        if (juce::String (p.id) == paramId)
            stored.setProperty (juce::Identifier (p.property), value, nullptr);
}

} // namespace carve::sync
