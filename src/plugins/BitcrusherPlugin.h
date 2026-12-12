#pragma once

#include "KernelPlugin.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The first plugin on Carve's own type: its sound is kernels::bitcrusher
// (carve-core's port of it, where the build links carve-core), shown to
// tracktion through KernelPlugin.
using BitcrusherKernel = kernels::Ported<kernels::bitcrusher::Bitcrusher>;
using BitcrusherPlugin = KernelPlugin<BitcrusherKernel>;

} // namespace carve::plugins
