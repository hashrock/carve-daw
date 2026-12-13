#pragma once

#include <memory>

#include "PluginType.h"
#include "UtauKernel.h"
#include "UtauSinger.h"

namespace carve::plugins
{

// A UTAU singer, as an internal instrument: UtauKernel. What it sings is
// prepared by its UtauSinger, the one kept for the generator's model id
// (LiveShared), which carve-core and the editor share.
struct UtauPlugin : PluginType<UtauKernel> {};

} // namespace carve::plugins
