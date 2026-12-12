#pragma once

#include "KernelPlugin.h"
#include "kernels/stereoimager/StereoImager.h"

namespace carve::plugins
{

// The stereo image, for the master and the mastering chain; its sound is
// kernels::stereoimager. The window (EffectGraphs) draws and drags the two
// parameters by name.
class StereoImagerPlugin final : public KernelPlugin<kernels::stereoimager::StereoImager>
{
public:
    using KernelPlugin::KernelPlugin;

    static constexpr float monoOff = Kernel::monoOff;

    const te::AutomatableParameter::Ptr width = getParameterPtr (Kernel::width);           // percent
    const te::AutomatableParameter::Ptr monoBelow = getParameterPtr (Kernel::monoBelow);   // Hz (20 = off)
};

} // namespace carve::plugins
