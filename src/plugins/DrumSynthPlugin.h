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

};

} // namespace carve::plugins
