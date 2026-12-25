#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::distortion
{

// A drive stage into a soft-clipping waveshaper, with a tone control and a
// dry/wet mix. Deliberately small: the point is to have a distortion that
// travels with the song rather than to compete with a dedicated plugin.
class Distortion
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveDistortion", .name = "Distortion", .shortName = "Dist" };

    enum Parameter { driveDb, tone, mix, outputDb };
    static const std::array<ParameterInfo, 4> parameters;

    // Its editor, in the app and on the web (kernels/plugin/EditorLayout.h).
    static const layout::EditorLayout editorLayout;
};

} // namespace carve::kernels::distortion
