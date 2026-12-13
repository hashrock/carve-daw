#pragma once

#include "BassModelKernel.h"
#include "PluginType.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// An electric bass, as an internal instrument, modelled rather than recorded
// (BassModel.h): four strings, the right hand that plays them, the fretting
// hand, the pickups and an amp, computed a sample at a time. Nothing to load.
// (The Electric Bass beside it is the other way round: a recording, analysed
// and resynthesised.) E1 to E4.
//
// The sound is BassModelKernel's, played by its Rust port (carve-core/src/
// instruments/bass_model.rs, through kernels::RustPort), which carve-core
// plays as a CorePlugin; this names its parameters for the editor and reads
// back the strings it shows.
using BassModelPortKernel = kernels::Ported<BassModelKernel>;

struct BassModelPlugin : PluginType<BassModelPortKernel>
{
    using K = BassModelKernel;
    using StringState = K::StringState;


};

} // namespace carve::plugins
