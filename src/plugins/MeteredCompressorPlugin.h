#pragma once

#include "GainReduction.h"
#include "KernelPlugin.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The compressor's sound: carve-core's port where the build has it.
using CompressorKernel = kernels::Ported<kernels::compressor::Compressor>;

// The insert compressor; its sound is kernels::compressor.
//
// Songs say "compressor", tracktion's name; EffectTypes builds this for it
// (a song saved since says carveCompressor, which reads the same). It was
// once tracktion's compressor with a meter bolted on, hence the name.
//
// Beyond the kernel's parameters it has what the mixer's sidechain needs:
// a third input channel for the trigger (getChannelNames), and the
// sidechainTrigger property MixerSync sets when a source is wired to it.
class MeteredCompressorPlugin final : public KernelPlugin<CompressorKernel>,
                                      public GainReductionSource
{
public:
    explicit MeteredCompressorPlugin (te::PluginCreationInfo);

    // Whether the trigger channel drives the detector (MixerSync sets it).
    juce::CachedValue<bool> useSidechainTrigger;

    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override;
    void applyToBuffer (const te::PluginRenderContext&) override;

    // Zero or less, in dB; zero while there is nothing to compress.
    float getGainReductionDb() const noexcept override
    {
        return getShared().reductionDb.load (std::memory_order_relaxed);
    }
};

} // namespace carve::plugins
