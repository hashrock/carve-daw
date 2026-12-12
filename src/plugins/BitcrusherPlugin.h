#pragma once

#include "KernelPlugin.h"
#include "kernels/bitcrusher/Bitcrusher.h"

namespace carve::plugins
{

// The first plugin on Carve's own type: its sound is kernels::bitcrusher,
// shown to tracktion through KernelPlugin.
using BitcrusherPlugin = KernelPlugin<kernels::bitcrusher::Bitcrusher>;

} // namespace carve::plugins
