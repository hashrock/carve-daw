#pragma once

#include "GainReduction.h"
#include "KernelPlugin.h"
#include "kernels/limiter/Limiter.h"

namespace carve::plugins
{

// A brickwall limiter, and the reason every new song has one on its master;
// its sound is kernels::limiter.
class LimiterPlugin final : public KernelPlugin<kernels::limiter::Limiter>,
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
