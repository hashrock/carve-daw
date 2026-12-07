#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../BassModelPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Modelled Bass: its own table (BassModel.h), which the model's tests play
    // without the engine, written out as the plugin's properties. The legato
    // setting is how the part is written, not the sound: a preset leaves it.
    Bank make()
    {
        Bank bank { BassModelPlugin::xmlTypeName, { "legato" }, {} };

        for (int i = 0; i < bassmodel::numFactoryPresets; ++i)
        {
            const auto o = bassmodel::getFactoryPreset (i);
            bank.presets.push_back ({ bassmodel::getFactoryPresetName (i), {
                { "style", (double) o.style }, { "pluck", o.pluck }, { "pickup", o.pickup }, { "height", o.height },
                { "tone", o.tone }, { "action", o.action }, { "sustain", o.sustain }, { "bright", o.bright },
                { "mute", o.mute }, { "slide", o.slide }, { "fretless", o.fretless ? 1.0 : 0.0 },
                { "drive", o.drive }, { "amp", o.amp }, { "volume", o.volume } } });
        }

        return bank;
    }
} // namespace

Bank bassModel()  { return make(); }

} // namespace carve::plugins::presets::banks
