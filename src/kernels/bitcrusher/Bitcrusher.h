#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::bitcrusher
{

// Lo-fi by arithmetic: fewer bits and a lower sample rate.
//
// Two stages, each the crudest honest version of itself. Rate is a
// sample-and-hold that only takes a new input sample every so often, with no
// anti-aliasing filter in front of it -- the aliasing *is* the sound. Bits
// rounds what comes out of that onto a coarser grid. Mix blends the result
// back over the dry signal and Output trims the level.
//
// Both controls are continuous: the hold is driven by a fractional phase
// rather than an integer divider, and the step size is 2^(1-bits) for any
// real bit count, so sweeping either under automation glides rather than
// clicking between a handful of settings.
class Bitcrusher
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveBitcrusher", .name = "Bitcrusher", .shortName = "Crush" };

    enum Parameter { bits, rateHz, mix, outputDb };
    static const std::array<ParameterInfo, 4> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;
};

} // namespace carve::kernels::bitcrusher
