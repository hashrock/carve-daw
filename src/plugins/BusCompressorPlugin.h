#pragma once

#include "GainReduction.h"
#include "InstrumentFx.h"   // plugins::fx, as the kit's panel spells it
#include "KernelPlugin.h"
#include "kernels/buscompressor/BusCompressor.h"

namespace carve::plugins
{

// The Acoustic Drums' bus compressor as an insert of its own; its sound is
// kernels::buscompressor.
//
// It keeps the names the drum kit's compressor has -- comp* parameters,
// isCompressorOn and the rest -- so the panel that draws the one (see
// CompressorPanel in InstrumentFxPanels.h) draws this too. As an insert it
// is always on; the slot's own bypass switches it off.
class BusCompressorPlugin final : public KernelPlugin<kernels::buscompressor::BusCompressor>,
                                  public GainReductionSource
{
public:
    using KernelPlugin::KernelPlugin;

    const te::AutomatableParameter::Ptr compThreshold = getParameterPtr (Kernel::threshold),
                                        compRatio = getParameterPtr (Kernel::ratio),
                                        compAttack = getParameterPtr (Kernel::attack),
                                        compRelease = getParameterPtr (Kernel::release),
                                        compMakeup = getParameterPtr (Kernel::makeup),
                                        compMix = getParameterPtr (Kernel::mix);

    bool isCompressorOn() const  { return true; }
    void setCompressorOn (bool)  {}

    fx::BusCompressor::Settings getCompressorSettings() const
    {
        // Not "values": MSVC counts the base's private member as shadowed (C4458).
        std::array<float, numParameters> now;
        for (size_t i = 0; i < numParameters; ++i)
            now[i] = getParameterPtr (i)->getCurrentValue();
        return Kernel::settingsFor (now);
    }

    const fx::LevelHistory& getCompressorHistory() const  { return getShared().history; }

    float getGainReductionDb() const noexcept override
    {
        return getShared().reductionDb.load (std::memory_order_relaxed);
    }
};

} // namespace carve::plugins
