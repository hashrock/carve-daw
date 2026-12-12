#pragma once

#include "GainReduction.h"
#include "KernelPlugin.h"
#include "kernels/limiter/Limiter.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The limiter's sound: carve-core's port where the build has it.
using LimiterKernel = kernels::Ported<kernels::limiter::Limiter>;

// A brickwall limiter, and the reason every new song has one on its master;
// its sound is kernels::limiter.
class LimiterPlugin final : public KernelPlugin<LimiterKernel>,
                            public GainReductionSource
{
public:
    using KernelPlugin::KernelPlugin;

    float getGainReductionDb() const noexcept override
    {
        return getShared().gainReductionDb.load (std::memory_order_relaxed);
    }
};

} // namespace carve::plugins
