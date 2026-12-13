#pragma once

#include "PluginType.h"
#include "kernels/stereoimager/StereoImager.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The stereo image, for the master and the mastering chain; its sound is
// kernels::stereoimager. Its window edits StereoImagerTarget
// (EffectTargets.h).
// The sound: carve-core's port of kernels::stereoimager::StereoImager (kernels/plugin/RustPort.h).
using StereoImagerKernel = kernels::Ported<kernels::stereoimager::StereoImager>;

struct StereoImagerPlugin : PluginType<StereoImagerKernel>
{
};

} // namespace carve::plugins
