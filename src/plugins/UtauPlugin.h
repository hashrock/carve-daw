#pragma once

#include <memory>

#include "PluginType.h"
#include "UtauKernel.h"
#include "UtauSinger.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The singer as carve-core plays it: UtauKernel's description, with the
// sound from its Rust port (carve-core/src/instruments/utau.rs, through
// kernels::RustPort), handed the snippets through the kernel's Shared by
// its bridge.
using UtauPortKernel = kernels::Ported<UtauKernel>;

// A UTAU singer, as an internal instrument. What it sings is prepared by its
// UtauSinger, the one kept for the generator's model id (LiveShared), which
// carve-core and the editor share.
struct UtauPlugin : PluginType<UtauPortKernel> {};

} // namespace carve::plugins
