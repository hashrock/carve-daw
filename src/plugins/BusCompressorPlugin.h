#pragma once

#include "KernelPlugin.h"
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The bus compressor's sound: carve-core's port where the build has it.
using BusCompressorKernel = kernels::Ported<kernels::buscompressor::BusCompressor>;

// The Acoustic Drums' bus compressor as an insert of its own; its sound is
// kernels::buscompressor. Its window edits BusCompressorTarget
// (EffectTargets.h).
class BusCompressorPlugin final : public KernelPlugin<BusCompressorKernel>
{
public:
    using KernelPlugin::KernelPlugin;
};

} // namespace carve::plugins
