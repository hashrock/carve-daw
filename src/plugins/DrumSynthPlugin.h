#pragma once

#include "DrumSynthKernel.h"
#include "PluginType.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// An 808-style drum machine, as an internal instrument. The sound is
// DrumSynthKernel's, played by its Rust port (carve-core/src/instruments/
// drum_synth.rs, through kernels::RustPort), which carve-core plays as a
// CorePlugin; this names its parameters for the editor and reads back what
// the pads light from.
using DrumSynthPortKernel = kernels::Ported<DrumSynthKernel>;

struct DrumSynthPlugin : PluginType<DrumSynthPortKernel>
{
    using K = DrumSynthKernel;
    using Drum = K::Drum;
    using DrumActivity = K::DrumActivity;
    static constexpr int numDrums = K::numDrums;


    static int getNoteForDrum (Drum drum)          { return K::getNoteForDrum (drum); }
    static const char* getDrumName (Drum drum)     { return K::getDrumName (drum); }

};

} // namespace carve::plugins
