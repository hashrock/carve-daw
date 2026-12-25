#include "GabberKickKernel.h"

#include <algorithm>
#include <cmath>

namespace carve::plugins
{

const std::array<kernels::ParameterInfo, 0> GabberKickKernel::parameters {};

const kernels::layout::EditorLayout GabberKickKernel::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "kick-designer", .parameters = parameters, .items = {}
};

} // namespace carve::plugins
