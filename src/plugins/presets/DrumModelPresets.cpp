#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../DrumModelPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Modelled Drums. Tunings in semitones; mute, beater and stick as log2 of
    // a factor; glide, wires, levels and mics as factors; room 0..1. The
    // first preset is the kit as modelled.
    Bank make()
    {
        return { DrumModelPlugin::xmlTypeName, {}, {
            { "Studio Kit", {} },
            { "Fat Rock", {
                { "kickTune", -2 }, { "kickMute", 2.0 }, { "kickBeater", 1.0 }, { "kickLevel", 1.2 },
                { "snareTune", -2 }, { "snareMute", 0.5 }, { "snareStick", 0.8 }, { "snareRim", 1 },
                { "close", 1.3 }, { "room", 0.35 } } },
            { "Dead 70s", {
                { "kickMute", 3.2 }, { "snareMute", 1.5 }, { "snareWires", 0.7 },
                { "tom1Mute", 1.2 }, { "tom2Mute", 1.2 }, { "tom3Mute", 1.2 },
                { "overhead", 0.6 }, { "room", 0.05 }, { "volume", 1.2 } } },
            { "Big Room", {
                { "kickTune", -1 }, { "snareTune", -1 },
                { "tom1Glide", 1.5 }, { "tom2Glide", 1.5 }, { "tom3Glide", 1.5 },
                { "overhead", 1.4 }, { "room", 0.8 } } },
            { "Tight Funk", {
                { "kickTune", 2 }, { "kickMute", 2.8 },
                { "snareTune", 3 }, { "snareMute", 0.8 }, { "snareStick", 0.5 },
                { "room", 0.1 } } },
            { "Jazz Open", {
                { "kickTune", 5 }, { "kickMute", 0.8 },
                { "snareTune", 4 }, { "snareWires", 0.6 },
                { "tom1Tune", 4 }, { "tom2Tune", 4 }, { "tom3Tune", 4 },
                { "rideLevel", 1.0 }, { "close", 0.6 }, { "overhead", 1.4 }, { "room", 0.3 } } },
        } };
    }
} // namespace

Bank drumModel()  { return make(); }

} // namespace carve::plugins::presets::banks
