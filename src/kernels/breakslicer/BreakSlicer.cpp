#include "BreakSlicer.h"

namespace carve::kernels::breakslicer
{

const std::array<ParameterInfo, 0> BreakSlicer::parameters {};

const layout::EditorLayout BreakSlicer::editorLayout {
    .pluginType = info.xmlTypeName, .helpPage = "break", .parameters = parameters, .items = {}
};

} // namespace carve::kernels::breakslicer
