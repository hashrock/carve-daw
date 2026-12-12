#pragma once

#include "KernelPlugin.h"
#include "PianoKernel.h"

namespace carve::plugins
{

// An acoustic piano, as an internal instrument, modelled rather than sampled:
// hammers, strings, bridge, soundboard and room are computed a sample at a
// time (PianoModel.h). Nothing to load, and no two notes quite alike -- a
// string still ringing is struck again as it is, and the strings of the keys
// held down ring along with the ones played. A0 to C8, as on the instrument.
//
// The sound is PianoKernel's; this names its parameters for the editor and
// reads back what it shows.
class PianoPlugin final : public KernelPlugin<PianoKernel>
{
public:
    using K = PianoKernel;

    explicit PianoPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

};

} // namespace carve::plugins
