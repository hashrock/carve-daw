#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "InstrumentFx.h"
#include "PluginTarget.h"
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/overtop/Overtop.h"
#include "kernels/plugin/RustPort.h"
#include "kernels/stereoimager/StereoImager.h"

// What the effect windows edit (PluginTarget.h): an effect's knobs on its
// tree in the song, found by the effect's model id, and the pictures some of
// them draw from what plays (a meter, a history), read from the Shared the
// sync keeps for that id. The kernels are the ones the effects' shells play.
namespace carve::plugins
{

// Any of Carve's effects, by its PLUGIN type: the knobs its kernel's table
// lists (corePluginParameters), for a window that only lists them.
class EffectTarget final : public PluginTarget
{
public:
    explicit EffectTarget (PluginRef ref);

    // The name the type goes by, untranslated, as its window's title.
    juce::String getName() const;
};

//==============================================================================
class StereoImagerTarget final : public KernelTarget<kernels::Ported<kernels::stereoimager::StereoImager>>
{
public:
    using Imager = kernels::stereoimager::StereoImager;
    static constexpr float monoOff = Imager::monoOff;

    explicit StereoImagerTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    const ParameterPtr width = getParameterPtr (Imager::width);           // percent
    const ParameterPtr monoBelow = getParameterPtr (Imager::monoBelow);   // Hz (20 = off)
};

using EqualiserTarget = KernelTarget<kernels::Ported<kernels::effects::Equaliser>>;

class OvertopTarget final : public KernelTarget<kernels::Ported<kernels::overtop::Overtop>>
{
public:
    static constexpr int numBandsPublished = kernels::overtop::Overtop::numBands;

    explicit OvertopTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    float getBandLevelDb (int band) const noexcept
    {
        return getShared().bandLevelDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    float getBandGainDb (int band) const noexcept
    {
        return getShared().bandGainDb[(size_t) juce::jlimit (0, numBandsPublished - 1, band)].load (std::memory_order_relaxed);
    }

    const ParameterPtr thresholdDb = getParameterPtr (kernels::overtop::Overtop::thresholdDb);
};

// As the kit's compressor panel reads one (app/InstrumentFxPanels.h).
class BusCompressorTarget final : public KernelTarget<kernels::Ported<kernels::buscompressor::BusCompressor>>
{
public:
    explicit BusCompressorTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    const ParameterPtr compThreshold = getParameterPtr (Kernel::threshold),
                       compRatio = getParameterPtr (Kernel::ratio),
                       compAttack = getParameterPtr (Kernel::attack),
                       compRelease = getParameterPtr (Kernel::release),
                       compMakeup = getParameterPtr (Kernel::makeup),
                       compMix = getParameterPtr (Kernel::mix);

    bool isCompressorOn() const  { return true; }
    void setCompressorOn (bool)  {}

    fx::BusCompressor::Settings getCompressorSettings() const  { return Kernel::settingsFor (currentValues()); }
    const fx::LevelHistory& getCompressorHistory() const       { return getShared().history; }
    float getGainReductionDb() const noexcept                  { return getShared().reductionDb.load (std::memory_order_relaxed); }
};

class DuckerTarget final : public KernelTarget<kernels::Ported<kernels::ducker::Ducker>>
{
public:
    explicit DuckerTarget (PluginRef ref) : KernelTarget (std::move (ref)) {}

    double getSecondsSinceTrigger() const noexcept  { return getShared().sinceTrigger.load (std::memory_order_relaxed); }

    const ParameterPtr depth = getParameterPtr (Kernel::depth),
                       attack = getParameterPtr (Kernel::attack),
                       hold = getParameterPtr (Kernel::hold),
                       release = getParameterPtr (Kernel::release),
                       sync = getParameterPtr (Kernel::sync),
                       curve = getParameterPtr (Kernel::curve);
};

} // namespace carve::plugins
