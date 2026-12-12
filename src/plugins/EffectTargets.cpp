#include "EffectTargets.h"

#include "CorePlugin.h"

namespace carve::plugins
{

EffectTarget::EffectTarget (PluginRef ref) : PluginTarget (ref, ref.state["type"].toString())
{
    addParameters (corePluginParameters (getPluginType()));
}

juce::String EffectTarget::getName() const
{
    const auto* info = corePluginInfo (getPluginType());
    return info != nullptr ? juce::String (info->name) : getPluginType();
}

} // namespace carve::plugins
