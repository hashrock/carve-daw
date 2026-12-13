#pragma once

#include "PluginType.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/slate/Slate.h"

namespace carve::plugins
{

// Slate, the synth: kernels::slate's description, played by its Rust port
// (carve-core/src/instruments/slate.rs, through kernels::RustPort), which
// carve-core plays as a CorePlugin. It replaced tracktion's 4OSC;
// model/LegacyInstruments moves a song's 4OSC patch over when the song loads.
using SlateKernel = kernels::Ported<kernels::slate::Slate>;
using SlatePlugin = PluginType<SlateKernel>;

} // namespace carve::plugins
