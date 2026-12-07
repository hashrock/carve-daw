#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../ElectricBassPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Electric Bass. The legato technique and mono switch are how the part is
    // written: a preset leaves them.
    Bank make()
    {
        return { ElectricBassPlugin::xmlTypeName, { "technique", "mono" }, {
            { "Round Fingers", {
                { "attack", -3 }, { "tone", -1 }, { "body", 3 }, { "level", 5 } } },
            { "Thick Amp", {
                { "body", 4 }, { "tone", -0.5 },
                { "ampOn", 1 }, { "ampDrive", 0.4 }, { "ampBlend", 0.6 }, { "ampBass", 6 }, { "ampMid", 2 },
                { "ampMidFreq", 500 }, { "ampTreble", -2 }, { "ampLevel", 4 } } },
            { "Punchy Pick", {
                { "pick", 0.08 }, { "attack", 4 }, { "tone", 1.5 }, { "level", 1 },
                { "ampOn", 1 }, { "ampDrive", 0.3 }, { "ampMid", 4 }, { "ampMidFreq", 900 }, { "ampBass", 4 } } },
            { "Muted Motown", {
                { "pick", 0.25 }, { "mute", 0.6 }, { "tone", -3 }, { "body", 4 }, { "sustain", 0.6 }, { "level", 5 } } },
            { "Growl Drive", {
                { "buzz", 4 }, { "attack", 2 },
                { "ampOn", 1 }, { "ampDrive", 0.85 }, { "ampBlend", 0.8 }, { "ampMid", 6 }, { "ampMidFreq", 1000 },
                { "ampTreble", 3 }, { "ampLevel", 0 } } },
            { "Fretless Smooth", {
                { "fretless", 1 }, { "tone", -2 }, { "attack", -6 }, { "sustain", 1.6 }, { "slideTime", 0.2 }, { "level", 5 } } },
            { "Dub Deep", {
                { "attack", -10 }, { "tone", -5 }, { "body", 6 }, { "level", 1.5 },
                { "ampOn", 1 }, { "ampDrive", 0.15 }, { "ampBass", 8 }, { "ampTreble", -8 } } },
            { "Clanky Rock", {
                { "buzz", 6 }, { "attack", 6 }, { "tone", 1.5 },
                { "ampOn", 1 }, { "ampDrive", 0.5 }, { "ampTreble", 4 }, { "ampBass", 3 }, { "ampMid", 3 }, { "ampMidFreq", 1500 } } },
        } };
    }
} // namespace

Bank electricBass()  { return make(); }

} // namespace carve::plugins::presets::banks
