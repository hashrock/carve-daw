#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../AcousticDrumsPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Acoustic Drums. Per drum, `<drum>_<knob>`: level, attack, body and
    // noise in dB, tune in semitones, decay as a factor, tone in dB/oct. The
    // first preset is the recording as it was.
    Bank make()
    {
        return { AcousticDrumsPlugin::xmlTypeName, {}, {
            { "Natural Studio", {} },
            { "Tight Rock", {
                { "kick_attack", 3 }, { "kick_body", 3 }, { "kick_decay", 0.7 },
                { "snare_attack", 3 }, { "snare_body", 2 },
                { "htom_decay", 0.8 }, { "mtom_decay", 0.8 }, { "ltom_decay", 0.8 }, { "ftom_decay", 0.8 },
                { "compOn", 1 }, { "compThreshold", -20 }, { "compRatio", 4 }, { "compAttack", 10 },
                { "compRelease", 120 }, { "compMakeup", 6 }, { "compMix", 0.6 } } },
            { "Fat & Squashed", {
                { "kick_body", 4 }, { "kick_tune", -1 },
                { "snare_body", 3 }, { "snare_decay", 1.3 },
                { "compOn", 1 }, { "compThreshold", -28 }, { "compRatio", 8 }, { "compAttack", 3 },
                { "compRelease", 80 }, { "compMakeup", 12 }, { "compMix", 0.5 } } },
            { "Dry Funk", {
                { "kick_decay", 0.6 }, { "kick_attack", 2 },
                { "snare_decay", 0.7 }, { "snare_tone", 1 }, { "snare_tune", 1 },
                { "hhc_tone", 1 }, { "hho_decay", 0.7 },
                { "compOn", 1 }, { "compThreshold", -16 }, { "compRatio", 3 }, { "compAttack", 15 },
                { "compRelease", 100 }, { "compMakeup", 2 }, { "compMix", 0.8 } } },
            { "Big Toms Ballad", {
                { "kick_tune", -2 }, { "kick_body", 3 }, { "kick_decay", 1.3 },
                { "snare_decay", 1.5 }, { "snare_tune", -1 },
                { "htom_decay", 1.5 }, { "mtom_decay", 1.5 }, { "ltom_decay", 1.6 }, { "ftom_decay", 1.7 },
                { "crash_decay", 1.4 }, { "ride_decay", 1.3 } } },
            { "Lo-Fi Pitched Down", {
                { "kick_tune", -3 }, { "snare_tune", -3 }, { "rim_tune", -3 }, { "xstick_tune", -3 },
                { "hhc_tune", -3 }, { "hhp_tune", -3 }, { "hhh_tune", -3 }, { "hho_tune", -3 },
                { "htom_tune", -3 }, { "mtom_tune", -3 }, { "ltom_tune", -3 }, { "ftom_tune", -3 },
                { "crash_tune", -3 }, { "ride_tune", -3 },
                { "hhc_tone", -3 }, { "hho_tone", -3 }, { "crash_tone", -3 }, { "ride_tone", -3 },
                { "snare_tone", -2 }, { "snare_noise", -4 },
                { "compOn", 1 }, { "compThreshold", -26 }, { "compRatio", 6 }, { "compAttack", 5 },
                { "compRelease", 150 }, { "compMakeup", 9 }, { "compMix", 0.7 } } },
            { "Metal Click", {
                { "kick_attack", 8 }, { "kick_tone", 3 }, { "kick_decay", 0.5 },
                { "snare_attack", 4 }, { "snare_body", 2 },
                { "compOn", 1 }, { "compThreshold", -18 }, { "compRatio", 4 }, { "compAttack", 8 },
                { "compRelease", 90 }, { "compMakeup", 3 }, { "compMix", 0.7 } } },
        } };
    }
} // namespace

Bank acousticDrums()  { return make(); }

} // namespace carve::plugins::presets::banks
