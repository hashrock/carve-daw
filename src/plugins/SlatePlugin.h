#pragma once

#include "KernelPlugin.h"
#include "kernels/slate/Slate.h"

namespace carve::plugins
{

// Slate, the synth: kernels::slate, shown to tracktion through KernelPlugin.
// It replaced tracktion's 4OSC; model/LegacyInstruments moves a song's 4OSC
// patch over when the song loads.
using SlatePlugin = KernelPlugin<kernels::slate::Slate>;

} // namespace carve::plugins
