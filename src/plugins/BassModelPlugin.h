#pragma once

#include "BassModelKernel.h"
#include "KernelPlugin.h"

namespace carve::plugins
{

// An electric bass, as an internal instrument, modelled rather than recorded
// (BassModel.h): four strings, the right hand that plays them, the fretting
// hand, the pickups and an amp, computed a sample at a time. Nothing to load.
// (The Electric Bass beside it is the other way round: a recording, analysed
// and resynthesised.) E1 to E4.
//
// The sound is BassModelKernel's; this names its parameters for the editor
// and reads back the strings it shows.
class BassModelPlugin final : public KernelPlugin<BassModelKernel>
{
public:
    using K = BassModelKernel;
    using StringState = K::StringState;

    explicit BassModelPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

    const te::AutomatableParameter::Ptr style = getParameterPtr (K::style), pluck = getParameterPtr (K::pluck),
        pickup = getParameterPtr (K::pickup), height = getParameterPtr (K::height), tone = getParameterPtr (K::tone),
        action = getParameterPtr (K::action), sustain = getParameterPtr (K::sustain), bright = getParameterPtr (K::bright),
        mute = getParameterPtr (K::mute), slide = getParameterPtr (K::slide), fretless = getParameterPtr (K::fretless),
        legato = getParameterPtr (K::legato), drive = getParameterPtr (K::drive), amp = getParameterPtr (K::amp),
        volume = getParameterPtr (K::volume);

    const StringState& getStringState (int string) const
    {
        return getShared().strings[(size_t) juce::jlimit (0, bassmodel::numStrings - 1, string)];
    }
};

} // namespace carve::plugins
