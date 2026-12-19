#pragma once

#include "PluginType.h"
#include "kernels/multiband/MultibandCompressor.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The compressor with a band each for the lows, the mids and the highs:
// carve-core's port of kernels::multiband::MultibandCompressor.
using MultibandCompressorKernel = kernels::Ported<kernels::multiband::MultibandCompressor>;

struct MultibandCompressorPlugin : PluginType<MultibandCompressorKernel> {};

} // namespace carve::plugins
