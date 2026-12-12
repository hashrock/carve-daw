#pragma once

#include "KernelPlugin.h"
#include "kernels/stereoimager/StereoImager.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The stereo image, for the master and the mastering chain; its sound is
// kernels::stereoimager. Its window edits StereoImagerTarget
// (EffectTargets.h).
// The sound: carve-core's port of kernels::stereoimager::StereoImager where the build links carve-core,
// the C++ itself where it does not (kernels/plugin/RustPort.h).
using StereoImagerKernel = kernels::Ported<kernels::stereoimager::StereoImager>;

class StereoImagerPlugin final : public KernelPlugin<StereoImagerKernel>
{
public:
    using KernelPlugin::KernelPlugin;
};

} // namespace carve::plugins
