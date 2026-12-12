#pragma once

#include "AcousticDrumsKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// A recorded acoustic kit, as an internal instrument -- without the samples.
// The sound is AcousticDrumsKernel's; this keeps the drums' knobs in the
// plugin's tree as plain properties and hands them to the kernel, names the
// compressor's parameters for the editor, and reads back what it shows.
class AcousticDrumsPlugin final : public KernelPlugin<AcousticDrumsKernel>
{
public:
    using K = AcousticDrumsKernel;
    using Group = K::Group;
    using Pad = K::Pad;
    using Param = K::Param;
    using ParamSpec = K::ParamSpec;
    static constexpr int numPads = K::numPads;
    static constexpr int numParams = K::numParams;

    explicit AcousticDrumsPlugin (te::PluginCreationInfo);
    ~AcousticDrumsPlugin() override;

    void restorePluginStateFromValueTree (const juce::ValueTree&) override;

    static const std::array<Pad, numPads>& getPads()            { return K::getPads(); }
    static const char* getGroupName (Group group)               { return K::getGroupName (group); }
    static int getPadForNote (int note)                         { return K::getPadForNote (note); }
    static const ParamSpec& getParamSpec (Param p)              { return K::getParamSpec (p); }
    static juce::String formatValue (Param p, float value)      { return K::formatValue (p, value); }
    static const ctd::Kit* getKit()                             { return K::getKit(); }

    // For the editor's drawings (AcousticDrumsTarget): the kit's instrument
    // for a pad (null if the kit failed to load).
    static const ctd::Instrument* getInstrument (int pad);

    // The property a pad's setting is stored as.
    static juce::Identifier getPropertyId (int pad, Param);

    // What the decoder would be handed for a pad, for its settings as `tree`
    // stores them.
    static ctd::RenderOptions getRenderOptions (int pad, const juce::ValueTree& tree);

    // The pads' knobs and the compressor switch as `tree` (a PLUGIN tree of
    // this type) has them, into a kernel's Shared: this plugin's own, or
    // carve-core's (CorePlugin).
    static void readValues (const juce::ValueTree& tree, K::Shared&);

private:
    struct ParamWatcher : juce::ValueTree::Listener
    {
        explicit ParamWatcher (AcousticDrumsPlugin& p) : owner (p) {}
        void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override  { owner.readValuesFromState(); }
        AcousticDrumsPlugin& owner;
    };

    void readValuesFromState();

    juce::CachedValue<bool> compOnValue;
    ParamWatcher watcher { *this };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AcousticDrumsPlugin)
};

} // namespace carve::plugins
