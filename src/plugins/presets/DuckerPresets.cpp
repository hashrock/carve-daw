#include "FactoryBanks.h"

#include <algorithm>
#include <cmath>

#include "../DuckerPlugin.h"

namespace carve::plugins::presets::banks
{

namespace
{
    // Ducker. depth %, attack / hold / release ms, sync an index into
    // ducker::releaseDivisions (0 off, 3 1/8, 4 1/8., 5 1/4), curve -1..1.
    Bank make()
    {
        auto pump = [] (double depth, double attack, double hold, double release, int sync, double curve)
        {
            return std::vector<Setting> { { "depth", depth }, { "attack", attack }, { "hold", hold },
                                          { "release", release }, { "sync", (double) sync }, { "curve", curve } };
        };

        return { DuckerPlugin::xmlTypeName, {}, {
            // The plugin's defaults, so a new ducker reads as this preset.
            { "Pump: Classic", {} },
            { "Pump: Quarter Swell", pump (90, 2, 10, 200, 5, 0.5) },
            { "Pump: Eighth", pump (75, 2, 0, 200, 3, 0.3) },
            { "Pump: Hardcore", pump (100, 1, 30, 120, 0, 0.6) },
            { "Pump: Gentle", pump (40, 10, 0, 300, 0, -0.4) },
            { "Clear the Kick Only", pump (60, 1, 20, 60, 0, -0.5) },
        } };
    }
} // namespace

Bank ducker()  { return make(); }

} // namespace carve::plugins::presets::banks
