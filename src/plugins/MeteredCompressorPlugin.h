#pragma once

#include "PluginType.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The compressor's sound: carve-core's port where the build has it.
using CompressorKernel = kernels::Ported<kernels::compressor::Compressor>;

// The insert compressor; its sound is kernels::compressor.
//
// Songs say "compressor", tracktion's name for the one it once was;
// EffectTypes reads it as this (a song saved since says carveCompressor,
// which reads the same). It was tracktion's compressor with a meter bolted
// on, hence the name. Its sidechainTrigger property says whether the
// mixer's sidechain drives the detector.
struct MeteredCompressorPlugin : PluginType<CompressorKernel> {};

} // namespace carve::plugins
