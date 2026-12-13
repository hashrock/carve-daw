#pragma once

#include <array>
#include <memory>
#include <vector>

#include "PluginType.h"
#include "kernels/wavetable/WavetableKernel.h"

namespace carve::plugins
{

namespace wt = kernels::wt;

// The Wavetable synth, as an internal instrument: two wavetable oscillators
// with unison and warp, a sub, noise, a multimode filter, three envelopes,
// two LFOs and an eight-slot modulation matrix.
//
// The sound is the kernel's (kernels/wavetable/WavetableKernel). The choices
// (tables, warp modes, filter type, matrix routings, unison count) are plain
// properties of the tree, and the tables imported or factory; CorePlugin
// reads both and hands them to the kernel through its Shared.
struct WavetablePlugin : PluginType<wt::WavetableKernel> {};

} // namespace carve::plugins
