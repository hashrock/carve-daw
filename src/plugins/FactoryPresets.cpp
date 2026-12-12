#include "FactoryPresets.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "EffectId.h"
#include "GabberKickPlugin.h"
#include "HostedPlugin.h"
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

    const Bank* findBank (te::Plugin& plugin)
    {
        if (dynamic_cast<plugins::HostedPlugin*> (&plugin) != nullptr)
            return nullptr;

        const auto type = plugin.getPluginType();

        for (const auto& bank : getBanks())
            if (type == bank.pluginType)
                return &bank;

        return nullptr;
    }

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
    bool isAtDefault (te::Plugin& plugin, const juce::Identifier& property)
    {
        if (auto* bound = dynamic_cast<ModelBound*> (&plugin))
        {
            for (size_t i = 0; i < bound->getNumParameters(); ++i)
                if (const auto& parameter = bound->getParameter (i); parameter.property == property)
                    if (const auto value = parameter.getDefaultValue())
                        return sameValue (bound->getEditState()[property], (double) *value);

            return false;
        }

        for (auto* parameter : plugin.getAutomatableParameters())
            if (parameter != nullptr && parameter->paramID == property.toString())
                if (const auto value = parameter->getDefaultValue())
                    return sameValue (plugin.state[property], (double) *value);

        return false;
    }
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

void replaceSettings (te::Plugin& plugin, const juce::ValueTree& stored,
                      const juce::Array<juce::Identifier>& keep)
{
    // Deliberately not Plugin::restorePluginStateFromValueTree(): the base
    // implementation is a jassertfalse, and several of the internal effects the
    // app offers -- lowpass among them -- never override it. Writing the
    // properties is what the ones that do override it do anyway, because the
    // tree is the store.
    // A Carve plugin's settings are the song's (Parameter.h): written there,
    // as one undo step, and the sync copies them into the plugin.
    auto* bound = dynamic_cast<ModelBound*> (&plugin);
    auto state = bound != nullptr ? bound->getEditState() : plugin.state;
    auto* um = bound != nullptr ? bound->getEditUndoManager() : nullptr;

    if (um != nullptr)
        um->beginNewTransaction();

    auto leftAlone = [&keep] (const juce::Identifier& name)
    {
        return isStructuralProperty (name) || keep.contains (name);
    };

    // A CachedValue returns its default while its property is absent, so a
    // plugin's tree only ever holds what has been moved away from the defaults
    // -- and a preset is exactly that much. Clearing the settings the preset
    // does not mention is therefore what puts them back to default; without
    // it, loading a second preset would leave the first one's stray values
    // behind.
    for (int i = state.getNumProperties(); --i >= 0;)
        if (const auto name = state.getPropertyName (i); ! leftAlone (name) && ! stored.hasProperty (name))
            state.removeProperty (name, um);

    for (int i = 0; i < stored.getNumProperties(); ++i)
        if (const auto name = stored.getPropertyName (i); ! leftAlone (name))
            state.setProperty (name, stored[name], um);

    // 4OSC keeps its modulation matrix in a child tree, and the same rule
    // applies to it: the preset's children replace the plugin's, and one the
    // preset does not carry goes away. Automation curves and the rest are
    // structural, so they stay where they were.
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

    // The parameters cache their value alongside the tree, and a property write
    // is not enough to move the cached one.
    for (auto* parameter : plugin.getAutomatableParameters())
        if (parameter != nullptr)
            parameter->updateFromAttachedValue();
}

//==============================================================================
juce::StringArray getFactoryPresetNames (te::Plugin& plugin)
{
    juce::StringArray names;

    if (dynamic_cast<GabberKickPlugin*> (&plugin) != nullptr)
    {
        for (int i = 0; i < gabber::numFactoryPresets; ++i)
            names.add (gabber::getFactoryPresetName (i));
    }
    else if (auto* bank = findBank (plugin))
    {
        for (const auto& preset : bank->presets)
            names.add (preset.name);
    }

    return names;
}

bool hasFactoryPresets (te::Plugin& plugin)
{
    return ! getFactoryPresetNames (plugin).isEmpty();
}

bool applyFactoryPreset (te::Plugin& plugin, int index)
{
    if (auto* kick = dynamic_cast<GabberKickPlugin*> (&plugin))
    {
        if (! juce::isPositiveAndBelow (index, gabber::numFactoryPresets))
            return false;

        kick->setPatch (gabber::getFactoryPreset (index));
        return true;
    }

    auto* bank = findBank (plugin);

    if (bank == nullptr || ! juce::isPositiveAndBelow (index, (int) bank->presets.size()))
        return false;

    juce::ValueTree stored (te::IDs::PLUGIN);

    for (const auto& setting : bank->presets[(size_t) index].settings)
        stored.setProperty (setting.id, setting.value, nullptr);

    replaceSettings (plugin, stored, keepList (*bank));
    return true;
}

int findMatchingFactoryPreset (te::Plugin& plugin)
{
    if (auto* kick = dynamic_cast<GabberKickPlugin*> (&plugin))
        return kick->getMatchingFactoryPreset();

    auto* bank = findBank (plugin);

    if (bank == nullptr)
        return -1;

    const auto keep = keepList (*bank);
    auto* bound = dynamic_cast<ModelBound*> (&plugin);
    const auto state = bound != nullptr ? bound->getEditState() : plugin.state;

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

} // namespace carve::plugins::presets
