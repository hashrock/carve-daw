#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include "AcousticDrumsKernel.h"
#include "PluginType.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The kit as it plays: AcousticDrumsKernel's description, played by its Rust
// port (carve-core/src/instruments/acoustic_drums, through kernels::RustPort),
// which carve-core plays as a CorePlugin.
using AcousticDrumsPortKernel = kernels::Ported<AcousticDrumsKernel>;

// A recorded acoustic kit, as an internal instrument -- without the samples.
// The sound is AcousticDrumsKernel's; the drums' knobs are plain properties
// of the plugin's tree, which these read and hand to the kernel.
struct AcousticDrumsPlugin : PluginType<AcousticDrumsPortKernel>
{
    using K = AcousticDrumsKernel;
    using Group = K::Group;
    using Pad = K::Pad;
    using Param = K::Param;
    using ParamSpec = K::ParamSpec;
    static constexpr int numPads = K::numPads;
    static constexpr int numParams = K::numParams;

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
    // this type) has them, into a kernel's Shared (CorePlugin).
    static void readValues (const juce::ValueTree& tree, K::Shared&);
};

} // namespace carve::plugins
