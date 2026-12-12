#pragma once

#include "DuckerDsp.h"   // plugins::ducker, as the sync and the window spell it
#include "KernelPlugin.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The ducker's sound: carve-core's port where the build has it.
using DuckerKernel = kernels::Ported<kernels::ducker::Ducker>;

// Volume ducking keyed from a Kick Designer's notes; its sound is
// kernels::ducker.
//
// The trigger is chosen in the model (the effect's sidechainSource, limited
// to Kick Designer generators by model::Song::setDuckerTrigger), and the sync
// hands the Shared kept for the effect's model id the times that kick's notes
// start (syncDuckerTriggers, LiveSync.h).
class DuckerPlugin final : public KernelPlugin<DuckerKernel>
{
public:
    using KernelPlugin::KernelPlugin;
};

} // namespace carve::plugins
