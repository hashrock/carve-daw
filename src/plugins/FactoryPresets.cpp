#include "FactoryPresets.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "EffectId.h"
#include "GabberKickPlugin.h"
#include "Parameter.h"
#include "presets/FactoryBanks.h"

namespace carve::plugins::presets
{

namespace
{
    using namespace banks;

    const std::vector<Bank>& getBanks()
    {
        static const std::vector<Bank> all { slate(), drumSynth(), piano(), electricBass(), bassModel(),
                                               acousticDrums(), vocalModel(), wavetable(),
                                               ducker() };
        return all;
    }

    const Bank* findBank (const juce::String& type)
    {
        for (const auto& bank : getBanks())
            if (type == bank.pluginType)
                return &bank;

        return nullptr;
    }

    juce::String typeOf (const ModelBound& plugin)
    {
        return plugin.getEditState()[te::IDs::type].toString();
    }

    bool isKick (const juce::String& type)  { return type == GabberKickKernel::info.xmlTypeName; }

    juce::Array<juce::Identifier> keepList (const Bank& bank)
    {
        juce::Array<juce::Identifier> keep;

        for (auto* id : bank.keep)
            keep.add (id);

        return keep;
    }

    // Close enough to be the same knob position: a value that has been through
    // a float parameter and back is not bit-identical to the table's double,
    // and one that has been through a file is text.
    bool sameValue (const juce::var& a, double b)
    {
        // A tree read back from a saved song holds its numbers as text.
        if (a.isString() && ! a.toString().trim().containsOnly ("0123456789.-+eE"))
            return false;

        const auto v = a.isString() ? a.toString().getDoubleValue() : (double) a;
        return std::abs (v - b) <= 1.0e-4 * std::max (1.0, std::abs (b));
    }

    // Whether a property holds what its parameter reads while the property is
    // absent. Only automatable parameters know their default; a plain
    // property (a 4OSC wave shape, a switch) is never written back once
    // removed, so one that is present has been set.
    bool isAtDefault (ModelBound& plugin, const juce::Identifier& property)
    {
        for (size_t i = 0; i < plugin.getNumParameters(); ++i)
            if (const auto& parameter = plugin.getParameter (i); parameter.property == property)
                if (const auto value = parameter.getDefaultValue())
                    return sameValue (plugin.getEditState()[property], (double) *value);

        return false;
    }

    // The engine parameters of a shell cache their value beside its tree,
    // and a property write does not move the cached one.
    void refreshShellParameters (te::Plugin& plugin)
    {
        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter != nullptr)
                parameter->updateFromAttachedValue();
    }

    ModelBound* asBound (te::Plugin& plugin)  { return dynamic_cast<ModelBound*> (&plugin); }
} // namespace

//==============================================================================
// None of this may travel in a preset: `id` is the EditItemID, the window
// properties are where the editor was last opened, `enabled` is the bypass
// switch the user set on this slot, and carveEffectId is what EditSync
// reconciles the chain by -- copying that onto another plugin would leave two
// slots claiming the same effect.
bool isStructuralProperty (const juce::Identifier& property)
{
    return property == te::IDs::type
            || property == te::IDs::id
            || property == te::IDs::enabled
            || property == te::IDs::process
            || property == te::IDs::windowX
            || property == te::IDs::windowY
            || property == te::IDs::windowLocked
            || property == te::IDs::quickParamName
            || property == effectIdProperty;
}

// Automation belongs to the song, not to the sound: a preset load should
// leave a curve the user drew exactly where it was.
bool isStructuralChild (const juce::Identifier& type)
{
    return type == te::IDs::AUTOMATIONCURVE
            || type == te::IDs::MACROPARAMETERS
            || type == te::IDs::MODIFIERASSIGNMENTS;
}

void stripStructuralParts (juce::ValueTree& state)
{
    for (int i = state.getNumProperties(); --i >= 0;)
        if (const auto name = state.getPropertyName (i); isStructuralProperty (name))
            state.removeProperty (name, nullptr);

    for (int i = state.getNumChildren(); --i >= 0;)
        if (isStructuralChild (state.getChild (i).getType()))
            state.removeChild (i, nullptr);
}

void replaceSettings (ModelBound& plugin, const juce::ValueTree& stored,
                      const juce::Array<juce::Identifier>& keep)
{
    // A Carve plugin's settings are the song's (Parameter.h): written there,
    // as one undo step, and what plays follows the song.
    auto state = plugin.getEditState();
    auto* um = plugin.getEditUndoManager();

    if (um != nullptr)
        um->beginNewTransaction();

    auto leftAlone = [&keep] (const juce::Identifier& name)
    {
        return isStructuralProperty (name) || keep.contains (name);
    };

    // A parameter reads its default while its property is absent, so a
    // plugin's tree only ever holds what has been moved away from the
    // defaults -- and a preset is exactly that much. Clearing the settings the
    // preset does not mention is therefore what puts them back to default;
    // without it, loading a second preset would leave the first one's stray
    // values behind.
    for (int i = state.getNumProperties(); --i >= 0;)
        if (const auto name = state.getPropertyName (i); ! leftAlone (name) && ! stored.hasProperty (name))
            state.removeProperty (name, um);

    for (int i = 0; i < stored.getNumProperties(); ++i)
        if (const auto name = stored.getPropertyName (i); ! leftAlone (name))
            state.setProperty (name, stored[name], um);

    // Slate and the Wavetable keep their modulation matrix in a child tree,
    // and the same rule applies to it: the preset's children replace the
    // plugin's, and one the preset does not carry goes away. Automation
    // curves and the rest are structural, so they stay where they were.
    for (int i = state.getNumChildren(); --i >= 0;)
        if (const auto type = state.getChild (i).getType();
            ! isStructuralChild (type) && ! stored.getChildWithName (type).isValid())
            state.removeChild (i, um);

    for (const auto& child : stored)
    {
        if (isStructuralChild (child.getType()))
            continue;

        state.removeChild (state.getChildWithName (child.getType()), um);
        state.appendChild (child.createCopy(), um);
    }
}

//==============================================================================
juce::StringArray getFactoryPresetNames (const juce::String& pluginType)
{
    juce::StringArray names;

    if (isKick (pluginType))
    {
        for (int i = 0; i < gabber::numFactoryPresets; ++i)
            names.add (gabber::getFactoryPresetName (i));
    }
    else if (auto* bank = findBank (pluginType))
    {
        for (const auto& preset : bank->presets)
            names.add (preset.name);
    }

    return names;
}

bool applyFactoryPreset (ModelBound& plugin, int index)
{
    const auto type = typeOf (plugin);

    // The kick's patch is more than its properties' defaults: all of it is
    // written, as its window writes a patch.
    if (isKick (type))
    {
        if (! juce::isPositiveAndBelow (index, gabber::numFactoryPresets))
            return false;

        auto state = plugin.getEditState();
        auto* um = plugin.getEditUndoManager();

        if (um != nullptr)
            um->beginNewTransaction ("Kick Designer");

        for (const auto& [id, value] : GabberKickPlugin::patchProperties (gabber::getFactoryPreset (index)))
            if (! state.hasProperty (id) || ! (state[id] == value))
                state.setProperty (id, value, um);

        return true;
    }

    auto* bank = findBank (type);

    if (bank == nullptr || ! juce::isPositiveAndBelow (index, (int) bank->presets.size()))
        return false;

    juce::ValueTree stored (te::IDs::PLUGIN);

    for (const auto& setting : bank->presets[(size_t) index].settings)
        stored.setProperty (setting.id, setting.value, nullptr);

    replaceSettings (plugin, stored, keepList (*bank));
    return true;
}

int findMatchingFactoryPreset (ModelBound& plugin)
{
    const auto type = typeOf (plugin);

    if (isKick (type))
        return GabberKickPlugin::findFactoryPreset (GabberKickPlugin::readPatch (plugin.getEditState()));

    auto* bank = findBank (type);

    if (bank == nullptr)
        return -1;

    const auto keep = keepList (*bank);
    const auto state = plugin.getEditState();

    for (int i = 0; i < (int) bank->presets.size(); ++i)
    {
        const auto& settings = bank->presets[(size_t) i].settings;
        bool matches = true;

        // Every setting the preset makes is in the tree, at its value...
        for (const auto& setting : settings)
            if (! state.hasProperty (setting.id) || ! sameValue (state[setting.id], setting.value))
                matches = false;

        // ...and nothing else has been moved. A setting the preset leaves out
        // can still be in the tree, at its default: clearing it makes its
        // parameter write the default straight back.
        for (int p = 0; matches && p < state.getNumProperties(); ++p)
        {
            const auto name = state.getPropertyName (p);

            if (isStructuralProperty (name) || keep.contains (name)
                 || std::any_of (settings.begin(), settings.end(),
                                 [&name] (const Setting& s) { return name == s.id; }))
                continue;

            if (! isAtDefault (plugin, name))
                matches = false;
        }

        if (matches)
            return i;
    }

    return -1;
}

//==============================================================================
juce::StringArray getFactoryPresetNames (te::Plugin& plugin)
{
    auto* bound = asBound (plugin);
    return bound != nullptr ? getFactoryPresetNames (typeOf (*bound)) : juce::StringArray();
}

bool hasFactoryPresets (te::Plugin& plugin)
{
    return ! getFactoryPresetNames (plugin).isEmpty();
}

bool applyFactoryPreset (te::Plugin& plugin, int index)
{
    auto* bound = asBound (plugin);

    if (bound == nullptr || ! applyFactoryPreset (*bound, index))
        return false;

    // A shell no song is bound to edits its own tree: its engine parameters
    // catch up here, as the sync has them do for a bound one.
    refreshShellParameters (plugin);
    return true;
}

int findMatchingFactoryPreset (te::Plugin& plugin)
{
    auto* bound = asBound (plugin);
    return bound != nullptr ? findMatchingFactoryPreset (*bound) : -1;
}

} // namespace carve::plugins::presets
