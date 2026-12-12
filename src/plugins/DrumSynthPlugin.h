#pragma once

#include "DrumSynthKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// An 808-style drum machine, as an internal instrument. The sound is
// DrumSynthKernel's; this names its parameters for the editor and reads back
// what the pads light from.
class DrumSynthPlugin final : public KernelPlugin<DrumSynthKernel>
{
public:
    using K = DrumSynthKernel;
    using Drum = K::Drum;
    using DrumActivity = K::DrumActivity;
    static constexpr int numDrums = K::numDrums;

    explicit DrumSynthPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

    static int getNoteForDrum (Drum drum)          { return K::getNoteForDrum (drum); }
    static const char* getDrumName (Drum drum)     { return K::getDrumName (drum); }

    DrumActivity getActivity (Drum drum) const
    {
        DrumActivity activity;
        activity.hits = getShared().hitCounts[(size_t) drum].load (std::memory_order_relaxed);
        activity.sounding = getShared().soundingDrums[(size_t) drum].load (std::memory_order_relaxed);
        return activity;
    }

    const te::AutomatableParameter::Ptr kickTune = getParameterPtr (K::kickTune), kickDecay = getParameterPtr (K::kickDecay),
        kickSweep = getParameterPtr (K::kickSweep), kickDrive = getParameterPtr (K::kickDrive),
        kickClick = getParameterPtr (K::kickClick), snareSnappy = getParameterPtr (K::snareSnappy),
        snareDecay = getParameterPtr (K::snareDecay), clapDecay = getParameterPtr (K::clapDecay),
        closedHatDecay = getParameterPtr (K::closedHatDecay), openHatDecay = getParameterPtr (K::openHatDecay),
        tomDecay = getParameterPtr (K::tomDecay), kickLevel = getParameterPtr (K::kickLevel),
        rimLevel = getParameterPtr (K::rimLevel), snareLevel = getParameterPtr (K::snareLevel),
        clapLevel = getParameterPtr (K::clapLevel), closedHatLevel = getParameterPtr (K::closedHatLevel),
        openHatLevel = getParameterPtr (K::openHatLevel), tomLevel = getParameterPtr (K::tomLevel),
        cowbellLevel = getParameterPtr (K::cowbellLevel);
};

} // namespace carve::plugins
