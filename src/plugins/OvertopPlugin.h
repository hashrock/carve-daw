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
};

} // namespace carve::plugins
