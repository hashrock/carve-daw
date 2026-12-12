#pragma once

// The output stages moved to the kernels (kernels/fx/InstrumentFx.h), where
// a kernel can use them; the plugins and the editors still say plugins::fx.
#include "kernels/fx/InstrumentFx.h"

namespace carve::plugins
{
namespace fx = kernels::fx;
} // namespace carve::plugins
