#pragma once

#include <juce_data_structures/juce_data_structures.h>

// The property names inside a plugin's own state tree (PLUGIN {type, ...}),
// for the plugins layer, which sits below the model and cannot use
// model/ModelIds.h. The format is the one tracktion's plugins saved, which
// every song made before Carve had its own engine stores, so the names stay
// as they were. PLUGIN, type, id and enabled are the same names the model
// declares; a juce::Identifier is its string, so the two compare equal.
namespace carve::plugins::ids
{

#define CARVE_DECLARE_ID(name) inline const juce::Identifier name { #name };

CARVE_DECLARE_ID (PLUGIN)
CARVE_DECLARE_ID (type)
CARVE_DECLARE_ID (id)
CARVE_DECLARE_ID (enabled)
CARVE_DECLARE_ID (process)
CARVE_DECLARE_ID (windowX)
CARVE_DECLARE_ID (windowY)
CARVE_DECLARE_ID (windowLocked)
CARVE_DECLARE_ID (quickParamName)
CARVE_DECLARE_ID (SIDECHAINCONNECTIONS)
CARVE_DECLARE_ID (srcChan)
CARVE_DECLARE_ID (dstChan)
CARVE_DECLARE_ID (AUTOMATIONCURVE)
CARVE_DECLARE_ID (MACROPARAMETERS)
CARVE_DECLARE_ID (MODIFIERASSIGNMENTS)

#undef CARVE_DECLARE_ID

} // namespace carve::plugins::ids
