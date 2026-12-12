#pragma once

#include "KernelPlugin.h"
#include "kernels/delay/Delay.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// A delay with the controls a delay is normally expected to have; its sound
// is kernels::delay. Built-in like the rest of ours, so its settings are
// plain properties in the .carve and a song opens without a plugin scan (see
// EngineSetup.h).
using DelayKernel = kernels::Ported<kernels::delay::Delay>;
using DelayPlugin = KernelPlugin<DelayKernel>;

} // namespace carve::plugins
