#include "ElectricBassPlugin.h"

namespace carve::plugins
{

ElectricBassPlugin::ElectricBassPlugin (te::PluginCreationInfo info) : KernelPlugin (info)
{
    auto um = getUndoManager();
    techniqueValue.referTo (state, "technique", um, "hammer");
    fretlessValue.referTo (state, "fretless", um, false);
    monoValue.referTo (state, "mono", um, true);
    ampOnValue.referTo (state, "ampOn", um, false);

    readSwitches();
    state.addListener (&watcher);
}

ElectricBassPlugin::~ElectricBassPlugin()
{
    // Before the members go, as KernelPlugin's own call would be too late
    // for a listener that looks at this class.
    notifyListenersOfDeletion();
    state.removeListener (&watcher);
}

void ElectricBassPlugin::restorePluginStateFromValueTree (const juce::ValueTree& v)
{
    te::copyPropertiesToCachedValues (v, monoValue, fretlessValue, ampOnValue);

    // Not through copyPropertiesToCachedValues: its String (var) cast is
    // ambiguous under MSVC, which stops the Windows build.
    if (auto p = v.getPropertyPointer (techniqueValue.getPropertyID()))
        techniqueValue = p->toString();
    else
        techniqueValue.resetToDefault();

    KernelPlugin::restorePluginStateFromValueTree (v);
    readSwitches();
}

void ElectricBassPlugin::readSwitches()
{
    const auto name = techniqueValue.get();
    auto& shared = getShared();
    shared.technique.store (name == "pluck" ? 0 : name == "slide" ? 2 : 1, std::memory_order_relaxed);
    shared.mono.store (monoValue.get(), std::memory_order_relaxed);
    shared.fretless.store (fretlessValue.get(), std::memory_order_relaxed);
    shared.ampOn.store (ampOnValue.get(), std::memory_order_relaxed);
}

void ElectricBassPlugin::setTechnique (Technique t)
{
    techniqueValue = t == Technique::pluck ? "pluck" : t == Technique::slide ? "slide" : "hammer";
}

fx::BassAmp::Settings ElectricBassPlugin::getAmpSettings() const  { return K::makeAmpSettings (currentValues()); }
bass::Options ElectricBassPlugin::makeOptions() const            { return K::makeOptions (currentValues()); }

} // namespace carve::plugins
