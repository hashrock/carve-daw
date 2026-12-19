#pragma once

#include "PluginType.h"
#include "kernels/multiband/MultibandLimiter.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The limiter with a band each for the lows, the mids and the highs:
// carve-core's port of kernels::multiband::MultibandLimiter.
using MultibandLimiterKernel = kernels::Ported<kernels::multiband::MultibandLimiter>;

struct MultibandLimiterPlugin : PluginType<MultibandLimiterKernel> {};

} // namespace carve::plugins
