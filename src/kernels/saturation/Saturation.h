#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::saturation
{

// The gentle sibling of the Distortion: an asymmetric tanh waveshaper for
// warmth rather than grit, run at twice the rate so the harmonics it makes do
// not fold back down, with a tilt EQ after it and a DC blocker for the offset
// the asymmetry leaves.
class Saturation
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveSaturation", .name = "Saturation", .shortName = "Sat" };

    enum Parameter { driveDb, tone, mix, outputDb };
    static const std::array<ParameterInfo, 4> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;

    // It delays what passes through, by what the port says (RustPort).
    static constexpr bool reportsLatency = true;
};

} // namespace carve::kernels::saturation
