#pragma once

// The Ducker's arithmetic moved to the kernels (kernels/ducker/DuckerDsp.h),
// beside the kernel that runs it; the window and the tests still say
// plugins::ducker.
#include "kernels/ducker/DuckerDsp.h"

namespace carve::plugins
{
namespace ducker = kernels::ducker;
} // namespace carve::plugins
