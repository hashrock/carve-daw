#pragma once

#include <functional>

#include <vector>

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::plugins
{

// What a chain insert's sidechain input takes, if it has one.
enum class EffectSidechain
{
    none,
    audio,         // another generator's audio, post-fader (the compressor)
    kickTrigger    // a Kick Designer's note times (the Ducker; see Song::setDuckerTrigger)
};

// One internal insert effect: what the add menu, the slot row, the sync and
// the engine setup need to know about it, in one row, so adding an effect is
// adding a row. External plugins (VST3 / AU) are not in here -- they
// describe themselves.
//
// `type` is what the model stores and the menu adds: tracktion's xmlTypeName
// for tracktion's effects, our plugin's for our own.
struct EffectDescriptor
{
    const char* type;
    const char* menuName;      // the add menu's item
    const char* shortName;     // what fits on a 100px slot row

    // What the engine builds for `type` when it differs. The compressor: the
    // model keeps tracktion's "compressor" -- what every saved song says --
    // but the plugin built is our subclass with the gain-reduction reading,
    // which the registry only accepts under a name of its own. A song saved
    // since carries the subclass's name in its stored state, which passes
    // through unchanged.
    const char* engineType = nullptr;

    // A type older songs store for this effect, built as this one. The pitch
    // shifter: tracktion's needs a time-stretcher the build no longer has
    // (see PitchShifterPlugin.h); ours reads the same saved state.
    const char* legacyType = nullptr;

    EffectSidechain sidechain = EffectSidechain::none;

    // Registers our own plugin class with the engine; nullptr for tracktion's.
    void (*registerType) (te::PluginManager&) = nullptr;

    // Settings a brand new insert starts from where they differ from the
    // property defaults saved songs depend on, written into its PLUGIN tree;
    // nullptr for none.
    void (*writeInsertDefaults) (juce::ValueTree&) = nullptr;

    // Brings a stored state saved by an older engine type for this effect up
    // to what the engine type reads now (tracktion's filter kept its mode as
    // text); nullptr for none.
    void (*migrateState) (juce::ValueTree&) = nullptr;

    // The gain reduction the effect is pulling now, in dB, read from the
    // Shared the sync keeps for its model id (LiveShared::effectKey): what
    // its window's meter shows. nullptr for an effect with no such meter.
    std::function<float()> (*gainReductionOf) (const juce::String& modelKey) = nullptr;
};

// Every internal insert, in the add menu's order.
const std::vector<EffectDescriptor>& getEffectDescriptors();

// The row for a model type, its legacy type included; nullptr for an
// external plugin or a type nothing here knows.
const EffectDescriptor* findEffectDescriptor (const juce::String& type);

// The row for a live plugin, by the type the engine built it as.
const EffectDescriptor* findEffectDescriptor (te::Plugin&);

// The row for an effect whose PLUGIN tree says `builtType` (its engine type).
const EffectDescriptor* findBuiltEffectDescriptor (const juce::String& builtType);

// The type the engine builds for a model effect type: the row's engineType,
// the current type for a legacy one, else the type unchanged.
juce::String getEngineEffectType (const juce::String& type);

// Registers every effect class of our own (EngineSetup).
void registerEffectTypes (te::PluginManager&);

// The PLUGIN tree a new insert of model effect type `type` starts from: the
// engine's type for it and the row's new-insert settings. What EffectSync
// builds a new one from, and what carve-core plays until the song keeps one.
juce::ValueTree newEffectState (const juce::String& type);

// Applies the row's state migration, if any, to a stored state of `type`.
void migrateEffectState (const juce::String& type, juce::ValueTree& state);

} // namespace carve::plugins
