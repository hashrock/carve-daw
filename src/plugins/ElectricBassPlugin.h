#pragma once

#include "ElectricBassKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// A fingered electric bass, as an internal instrument, resynthesised from a
// 400KB analysis of a CC0 recording. The sound is ElectricBassKernel's; this
// names its parameters for the editor and keeps the switches that are not
// parameters (Left Hand, Mono, Fretless, the amp's on) in the plugin's state,
// handing them to the kernel.
class ElectricBassPlugin final : public KernelPlugin<ElectricBassKernel>
{
public:
    using K = ElectricBassKernel;
    using Technique = K::Technique;
    static constexpr int numTechniques = K::numTechniques;
    static constexpr const uint8_t* sysexId = K::sysexId;

    explicit ElectricBassPlugin (te::PluginCreationInfo);
    ~ElectricBassPlugin() override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    static const char* getTechniqueName (Technique t)  { return K::getTechniqueName (t); }
    static const bass::Kit* getKit()                   { return K::getKit(); }

    // The switches as `tree` (a PLUGIN tree of this type) has them, into a
    // kernel's Shared: this plugin's own, or carve-core's (CorePlugin).
    static void readSwitches (const juce::ValueTree& tree, K::Shared&);

private:
    void readSwitches();

    juce::CachedValue<juce::String> techniqueValue;
    juce::CachedValue<bool> monoValue, ampOnValue, fretlessValue;

    struct StateWatcher : juce::ValueTree::Listener
    {
        explicit StateWatcher (ElectricBassPlugin& p) : owner (p) {}
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { owner.readSwitches(); }
        ElectricBassPlugin& owner;
    };

    StateWatcher watcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ElectricBassPlugin)
};

} // namespace carve::plugins
