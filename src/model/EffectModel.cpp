// Effects and the chains that hold them.

#include "SongModel.h"
#include "SongTree.h"

#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// Effect

void Effect::setPlugin (const juce::PluginDescription& description, juce::UndoManager* um)
{
    if (auto xml = description.createXml())
        state.setProperty (ids::desc, xml->toString(), um);
}

std::optional<juce::PluginDescription> Effect::getPluginDescription() const
{
    if (auto xml = juce::parseXML (state[ids::desc].toString()))
    {
        juce::PluginDescription description;
        if (description.loadFromXml (*xml))
            return description;
    }
    return std::nullopt;
}

juce::ValueTree Effect::getInternalState() const
{
    return state.getChildWithName (te_pluginStateType);
}

void Effect::setInternalState (const juce::ValueTree& pluginState, juce::UndoManager* um)
{
    auto existing = state.getChildWithName (te_pluginStateType);

    // In place when there is one already. The capture before every save comes
    // through here without the undo manager, and swapping the node for a new
    // one would leave any undoable edit made to it acting on the old node.
    if (existing.isValid() && pluginState.isValid())
    {
        if (! existing.isEquivalentTo (pluginState))
            existing.copyPropertiesAndChildrenFrom (pluginState, um);

        return;
    }

    state.removeChild (existing, um);

    if (pluginState.isValid())
        state.appendChild (pluginState.createCopy(), um);
}

//==============================================================================
// EffectChain

juce::ValueTree EffectChain::getState() const
{
    const auto host = via.isNull() ? owner : owner.getChildWithName (via);
    return host.getChildWithName (ids::EFFECTS);
}

std::vector<Effect> EffectChain::getEffects() const
{
    return collectChildren<Effect> (getState(), ids::EFFECT);
}

std::optional<Effect> EffectChain::findEffect (const juce::String& effectId) const
{
    auto found = getState().getChildWithProperty (ids::id, effectId);
    return found.isValid() ? std::optional<Effect> (Effect (found)) : std::nullopt;
}

Effect EffectChain::addEffect (const juce::String& type,
                               const juce::PluginDescription* description,
                               juce::UndoManager* um)
{
    juce::ValueTree effect (ids::EFFECT);
    effect.setProperty (ids::id, newId(), nullptr);
    effect.setProperty (ids::type, type, nullptr);

    juce::ValueTree effects;

    if (via.isNull())
    {
        // Made outside the UndoManager, as it always has been for these
        // owners: undoing the first add leaves an empty EFFECTS behind, which
        // reads exactly like no EFFECTS at all.
        effects = getOrCreateChild (owner, ids::EFFECTS);
    }
    else
    {
        // Each level through the UndoManager, so undoing the first add takes
        // the nodes it made away with it -- the mastering chain's promise
        // that a song which never kept anything in it saves as before.
        auto host = owner.getChildWithName (via);

        if (! host.isValid())
        {
            host = juce::ValueTree (via);
            owner.appendChild (host, um);
        }

        effects = host.getChildWithName (ids::EFFECTS);

        if (! effects.isValid())
        {
            effects = juce::ValueTree (ids::EFFECTS);
            host.appendChild (effects, um);
        }
    }

    effects.appendChild (effect, um);

    Effect wrapper (effect);
    if (description != nullptr)
        wrapper.setPlugin (*description, um);

    return wrapper;
}

void EffectChain::removeEffect (const Effect& effect, juce::UndoManager* um)
{
    // What drives one of its parameters goes with it, in the same
    // transaction: an automation lane or a modulator's assignment names its
    // effect by id, and one left naming nothing drives nothing, shows a lane
    // for a parameter no chain has, and rides along in every save. Undo
    // brings the effect and what drove it back together. Only a generator
    // carries either today; the owner is asked rather than assumed, so a bus
    // given automation later is covered too.
    const auto id = effect.getId();

    if (auto lanes = owner.getChildWithName (ids::AUTOMATION); lanes.isValid())
        for (int i = lanes.getNumChildren(); --i >= 0;)
            if (const auto lane = lanes.getChild (i); lane.hasType (ids::AUTOCURVE) && lane[ids::target].toString() == id)
                lanes.removeChild (i, um);

    for (auto modifier : owner.getChildWithName (ids::MODIFIERS))
        for (int i = modifier.getNumChildren(); --i >= 0;)
            if (const auto assign = modifier.getChild (i); assign.hasType (ids::ASSIGN) && assign[ids::target].toString() == id)
                modifier.removeChild (i, um);

    getState().removeChild (effect.state, um);
}

void EffectChain::moveEffect (const Effect& effect, int newIndex, juce::UndoManager* um)
{
    auto effects = getState();
    const auto from = effects.indexOf (effect.state);

    if (from < 0)
        return;

    effects.moveChild (from, juce::jlimit (0, effects.getNumChildren() - 1, newIndex), um);
}

} // namespace carve::model
