#pragma once

#include <map>
#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "model/SongModel.h"

namespace te = tracktion;

namespace carve::plugins
{
class HostedInstance;
class UtauSinger;
class VocalModelSinger;
}

// The plugins a song plays, found from the song alone: each plugin's tree in
// the model and what the sync keeps for its model id (plugins::LiveShared).
// What carve-core (CoreSong.h, CoreRender.h) and the lists of what can be
// automated read, in place of the te::Plugins of an Edit.
namespace carve::sync
{

// One plugin a song plays, from the song alone. For one of Carve's,
// carve-core plays its own kernel (plugins/CorePlugin.h) from `state` -- its
// PLUGIN tree in the model, the knobs and every other setting as last set --
// and, in playback, the Shared kept for `key`, the plugin's model id
// (plugins/LiveShared.h). `hosted` is given for an external plugin: the
// instance the sync keeps for it (plugins/HostedInstance.h), which carve-core
// plays as it is. `madeUp`: a tree made here, the plugin's defaults, for a
// plugin whose settings the song does not keep (a sampler, a singer).
struct CorePluginRef
{
    juce::ValueTree state;
    std::shared_ptr<plugins::HostedInstance> hosted;
    juce::String key;
    bool madeUp = false;

    bool exists() const  { return state.isValid() || hosted != nullptr; }
};

// The plugin instances a song plays, found by the model's ids: the one thing
// carve-core needs that the song itself does not say.
class CoreInstances
{
public:
    virtual ~CoreInstances() = default;

    // A generator's instrument, or none (an audio generator, or a plugin
    // that could not be made).
    virtual CorePluginRef instrument (const juce::String& generatorId) = 0;

    // An insert effect by its owner: a generator's id, a bus's
    // ("group:<id>" or "return:<id>"), or empty for the master's chain.
    virtual CorePluginRef effect (const juce::String& ownerId, const juce::String& effectId) = 0;

    // What prepares the notes a singer's triggers name: one of the two for a
    // singer, neither for any other generator.
    struct Singer
    {
        plugins::UtauSinger* utau = nullptr;
        plugins::VocalModelSinger* vocalModel = nullptr;
    };
    virtual Singer singer (const juce::String& generatorId) = 0;
};

// Writes into the song the tree of each of Carve's plugins it keeps no
// settings for yet -- a generator or an effect just added, made from its
// defaults -- or keeps from before a migration renamed its knobs: the tree
// ModelInstances makes up for it, on the end of the generator or the effect,
// without the undo manager (a tree appended moves nothing the history
// remembers). What the windows edit and an undo puts back from then on. The
// app's sync runs it before each fill (LiveSync); a render needs none of it.
void storeMadeUpPluginStates (const model::Song&);

// The instances as the song names them: each plugin's tree in the song, and
// what the sync keeps for its model id (plugins::LiveShared) -- an external
// plugin's instance, a Carve plugin's Shared, a singer. No te::Plugin,
// te::Edit or EditSync is asked.
class ModelInstances : public CoreInstances
{
public:
    explicit ModelInstances (const model::Song& songToPlay);

    CorePluginRef instrument (const juce::String& generatorId) override;
    CorePluginRef effect (const juce::String& ownerId, const juce::String& effectId) override;

    // The singer kept for the generator's model id, made if there is none,
    // and told what the song says it sings with: the voicebank and the voice,
    // or the modelled voice's knobs and language. Message thread.
    Singer singer (const juce::String& generatorId) override;

private:
    const model::Song& song;
    std::map<juce::String, juce::ValueTree> effects;   // every EFFECT of the song, by id
};

// What a new instrument of PLUGIN type `type` starts as, for a generator the
// song keeps no settings for yet: the type's defaults, and for some a sound
// of their own (a new synth's). What InstrumentSync makes one from, and what
// carve-core plays until the song keeps one.
juce::ValueTree newInstrumentState (const juce::String& type);

// One parameter a generator's automation lane can follow: its instrument's
// (`target` model::AutomationLane::instrumentTarget) or one of its insert
// effects' (the effect's id). Read from the tables of Carve's plugins and the
// instances the sync keeps for external ones (ModelInstances): no te::Plugin.
struct AutomatableParameter
{
    juce::String target, paramId, name;
    float minimum = 0.0f, maximum = 1.0f, current = 0.0f;
};

// The generator's instrument's, then each effect's, in chain order; each
// name followed by `instrumentSuffix` or " (<the effect's short name>)".
std::vector<AutomatableParameter> automatableParametersOf (const model::Song&, const model::Generator&,
                                                           const juce::String& instrumentSuffix);

// One effect's (of any chain: a generator's, a bus's, the master's or the
// mastering chain's), `target` its id, named as they are.
std::vector<AutomatableParameter> effectParametersOf (const model::Song&, const model::Effect&);

// The name an effect goes by where there is little room: its plugin's.
juce::String effectShortName (const model::Song&, const model::Effect&);

// Sets one of the effect's parameters (`paramId`, in the range
// effectParametersOf gives): a Carve plugin's in the effect's tree in the
// song, stored now if the song kept none; an external plugin's on the
// instance the sync keeps for it. No undo: for a copy of a song nobody
// edits otherwise (the lab's).
void setEffectParameter (const model::Song&, model::Effect, const juce::String& paramId, float value);

} // namespace carve::sync
