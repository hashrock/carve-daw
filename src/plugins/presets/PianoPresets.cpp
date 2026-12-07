#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../PianoPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Modelled Piano. The pedal is how the part is played: a preset leaves it.
    Bank make()
    {
        return { PianoPlugin::xmlTypeName, { "pedal" }, {
            { "Concert Grand", {
                { "hardness", 0.2 }, { "brightness", 0.8 }, { "board", 1.2 }, { "reverb", 0.25 } } },
            { "Warm Felt", {
                { "hardness", -1.2 }, { "brightness", 0.25 }, { "knock", 1.6 }, { "board", 1.1 }, { "reverb", 0.2 } } },
            { "Bright Pop", {
                { "hardness", 1.0 }, { "brightness", 1.4 }, { "board", 1.1 }, { "reverb", 0.12 }, { "volume", 0.9 } } },
            { "Honky-Tonk", {
                { "hardness", 0.6 }, { "detune", 4.0 }, { "brightness", 1.0 }, { "reverb", 0.1 } } },
            { "Dry Close Mic", {
                { "brightness", 0.9 }, { "knock", 1.5 }, { "board", 0.85 }, { "reverb", 0.0 }, { "volume", 0.9 } } },
            { "Ballad Hall", {
                { "hardness", -0.3 }, { "sympathetic", 2.0 }, { "brightness", 0.5 }, { "reverb", 0.5 } } },
        } };
    }
} // namespace

Bank piano()  { return make(); }

} // namespace carve::plugins::presets::banks
