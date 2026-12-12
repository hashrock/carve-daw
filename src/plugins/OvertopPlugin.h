#pragma once

#include "KernelPlugin.h"
#include "kernels/overtop/Overtop.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// Overtop: three-band upward and downward compression; its sound is
// kernels::overtop. Built-in like the rest of ours, so its settings are plain
// properties in the .carve and a song opens without a plugin scan (see
// EngineSetup.h).
// The sound: carve-core's port of kernels::overtop::Overtop where the build links carve-core,
// the C++ itself where it does not (kernels/plugin/RustPort.h).
using OvertopKernel = kernels::Ported<kernels::overtop::Overtop>;

class OvertopPlugin final : public KernelPlugin<OvertopKernel>
{
public:
    using KernelPlugin::KernelPlugin;

    // What each band is hearing and what it is doing about it, for the
    // editor's display (OvertopGraph). Read on the message thread.
    static constexpr int numBandsPublished = kernels::overtop::Overtop::numBands;

    float getBandLevelDb (int band) const noexcept
    {
        return getShared().bandLevelDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    float getBandGainDb (int band) const noexcept
    {
        return getShared().bandGainDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    const te::AutomatableParameter::Ptr thresholdDb = getParameterPtr (kernels::overtop::Overtop::thresholdDb);
};

} // namespace carve::plugins
