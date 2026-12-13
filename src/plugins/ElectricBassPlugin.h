#pragma once

#include <juce_data_structures/juce_data_structures.h>

#include "ElectricBassKernel.h"
#include "PluginType.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The Electric Bass as it plays: ElectricBassKernel's description, played by
// its Rust port (carve-core/src/instruments/electric_bass, through
// kernels::RustPort), which carve-core plays as a CorePlugin.
using ElectricBassPortKernel = kernels::Ported<ElectricBassKernel>;

// A fingered electric bass, as an internal instrument, resynthesised from a
// 400KB analysis of a CC0 recording. The sound is ElectricBassKernel's; the
// switches that are not parameters (Left Hand, Mono, Fretless, the amp's on)
// are plain properties of the plugin's state, which readSwitches hands over.
struct ElectricBassPlugin : PluginType<ElectricBassPortKernel>
{
    using K = ElectricBassKernel;
    using Technique = K::Technique;
    static constexpr int numTechniques = K::numTechniques;
    static constexpr const uint8_t* sysexId = K::sysexId;

    static const char* getTechniqueName (Technique t)  { return K::getTechniqueName (t); }
    static const bass::Kit* getKit()                   { return K::getKit(); }

    // The switches as `tree` (a PLUGIN tree of this type) has them, into a
    // kernel's Shared (CorePlugin).
    static void readSwitches (const juce::ValueTree& tree, K::Shared&);
};

} // namespace carve::plugins
