#pragma once

#include "KernelPlugin.h"
#include "kernels/stereoimager/StereoImager.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The stereo image, for the master and the mastering chain; its sound is
// kernels::stereoimager. The window (EffectGraphs) draws and drags the two
// parameters by name.
// The sound: carve-core's port of kernels::stereoimager::StereoImager where the build links carve-core,
// the C++ itself where it does not (kernels/plugin/RustPort.h).
using StereoImagerKernel = kernels::Ported<kernels::stereoimager::StereoImager>;

class StereoImagerPlugin final : public KernelPlugin<StereoImagerKernel>
{
public:
    using KernelPlugin::KernelPlugin;

    static constexpr float monoOff = kernels::stereoimager::StereoImager::monoOff;

    const te::AutomatableParameter::Ptr width = getParameterPtr (kernels::stereoimager::StereoImager::width);           // percent
    const te::AutomatableParameter::Ptr monoBelow = getParameterPtr (kernels::stereoimager::StereoImager::monoBelow);   // Hz (20 = off)
};

} // namespace carve::plugins
