#pragma once

#include <juce_core/juce_core.h>

#include "kernels/plugin/EditorLayout.h"

namespace carve::plugins
{

// The types whose editor is a layout table (kernels/plugin/EditorLayout.h),
// and the table for one by its plugin type: nullptr for a type that has none
// yet. What reads it is anything that needs a type's layout or its help page
// without holding the type itself -- the preset bar's help button, the dump
// the web playground draws from.
std::span<const kernels::layout::EditorLayout* const> getEditorLayouts();

const kernels::layout::EditorLayout* findEditorLayout (const juce::String& pluginType);

} // namespace carve::plugins
