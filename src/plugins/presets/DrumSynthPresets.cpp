#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../DrumSynthPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Drum Synth. Tunes in Hz, decays in seconds, levels in dB (-24..+6);
    // drive, sweep, click and snappy 0..1.
    Bank make()
    {
        return { DrumSynthPlugin::xmlTypeName, {}, {
            { "808 Classic", {
                { "kickDecay", 0.8 } } },
            { "Trap Boom", {
                { "kickTune", 44 }, { "kickDecay", 1.6 }, { "kickSweep", 0.35 }, { "kickDrive", 0.35 },
                { "kickClick", 0.15 }, { "kickLevel", 2 },
                { "snareSnappy", 0.75 }, { "snareDecay", 0.18 }, { "clapDecay", 0.25 },
                { "closedHatDecay", 0.035 }, { "closedHatLevel", -3 }, { "openHatDecay", 0.35 } } },
            { "Punchy House", {
                { "kickTune", 54 }, { "kickDecay", 0.42 }, { "kickSweep", 0.6 }, { "kickDrive", 0.35 },
                { "kickClick", 0.5 }, { "kickLevel", 1 },
                { "clapDecay", 0.3 }, { "clapLevel", 1 },
                { "closedHatDecay", 0.05 }, { "openHatDecay", 0.32 } } },
            { "Techno Rumble", {
                { "kickTune", 47 }, { "kickDecay", 1.0 }, { "kickSweep", 0.55 }, { "kickDrive", 0.7 },
                { "kickClick", 0.4 }, { "kickLevel", 1 },
                { "closedHatDecay", 0.04 }, { "openHatDecay", 0.25 }, { "clapDecay", 0.35 } } },
            { "Hard Distorted", {
                { "kickTune", 52 }, { "kickDecay", 0.7 }, { "kickSweep", 0.7 }, { "kickDrive", 1.0 },
                { "kickClick", 0.8 },
                { "snareSnappy", 0.9 }, { "snareDecay", 0.22 }, { "snareLevel", 2 } } },
            { "Lo-Fi Dusty", {
                { "kickTune", 52 }, { "kickDecay", 0.5 }, { "kickDrive", 0.5 }, { "kickClick", 0.08 },
                { "snareSnappy", 0.35 }, { "snareDecay", 0.15 },
                { "closedHatDecay", 0.05 }, { "closedHatLevel", -8 }, { "openHatLevel", -8 }, { "rimLevel", -3 } } },
            { "Tight Funk", {
                { "kickTune", 58 }, { "kickDecay", 0.3 }, { "kickClick", 0.6 },
                { "snareSnappy", 0.85 }, { "snareDecay", 0.12 }, { "snareLevel", 2 },
                { "closedHatDecay", 0.03 }, { "openHatDecay", 0.2 }, { "tomDecay", 0.25 } } },
            { "Big Room Clap", {
                { "kickTune", 50 }, { "kickDecay", 0.6 }, { "kickDrive", 0.45 }, { "kickClick", 0.45 },
                { "clapDecay", 0.55 }, { "clapLevel", 3 },
                { "snareDecay", 0.3 }, { "openHatDecay", 0.6 }, { "tomDecay", 0.6 } } },
        } };
    }
} // namespace

Bank drumSynth()  { return make(); }

} // namespace carve::plugins::presets::banks
