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

    // A singer's instrument (UtauPlugin, VocalModelPlugin), which prepares
    // the notes its triggers name; null for any other.
    virtual te::Plugin* singer (const juce::String& generatorId) = 0;
};

// The instances as the song names them: each plugin's tree in the song, and
// what the sync keeps for its model id (plugins::LiveShared) -- an external
// plugin's instance, a Carve plugin's Shared. No te::Plugin, te::Edit or
// EditSync is asked, except `singers`, the Edit whose singers prepare the
// notes (until the preparing moves out of their tracktion plugins).
class ModelInstances : public CoreInstances
{
public:
    explicit ModelInstances (const model::Song& songToPlay, te::Edit* singers = nullptr);

    CorePluginRef instrument (const juce::String& generatorId) override;
    CorePluginRef effect (const juce::String& ownerId, const juce::String& effectId) override;
    te::Plugin* singer (const juce::String& generatorId) override;

private:
    const model::Song& song;
    te::Edit* singerEdit;
    std::map<juce::String, juce::ValueTree> effects;   // every EFFECT of the song, by id
};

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

} // namespace carve::sync
