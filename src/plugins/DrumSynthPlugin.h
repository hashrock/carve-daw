#pragma once

#include "DrumSynthKernel.h"
#include "PluginType.h"

namespace carve::plugins
{

// An 808-style drum machine, as an internal instrument. The sound is
// DrumSynthKernel's; this names its parameters for the editor and reads back
// what the pads light from.
struct DrumSynthPlugin : PluginType<DrumSynthKernel>
{
    using K = DrumSynthKernel;
    using Drum = K::Drum;
    using DrumActivity = K::DrumActivity;
    static constexpr int numDrums = K::numDrums;


    static int getNoteForDrum (Drum drum)          { return K::getNoteForDrum (drum); }
    static const char* getDrumName (Drum drum)     { return K::getDrumName (drum); }

};

} // namespace carve::plugins
