#pragma once

#include "KernelPlugin.h"
#include "kernels/overtop/Overtop.h"

namespace carve::plugins
{

// Overtop: three-band upward and downward compression; its sound is
// kernels::overtop. Built-in like the rest of ours, so its settings are plain
// properties in the .carve and a song opens without a plugin scan (see
// EngineSetup.h).
class OvertopPlugin final : public KernelPlugin<kernels::overtop::Overtop>
{
public:
    using KernelPlugin::KernelPlugin;

    // What each band is hearing and what it is doing about it, for the
    // editor's display (OvertopGraph). Read on the message thread.
    static constexpr int numBandsPublished = Kernel::numBands;

    float getBandLevelDb (int band) const noexcept
    {
        return getShared().bandLevelDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    float getBandGainDb (int band) const noexcept
    {
        return getShared().bandGainDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    const te::AutomatableParameter::Ptr thresholdDb = getParameterPtr (Kernel::thresholdDb);
};

} // namespace carve::plugins
