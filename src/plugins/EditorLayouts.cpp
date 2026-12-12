#include "EditorLayouts.h"

#include "DrumSynthKernel.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/effects/Filter.h"

namespace carve::plugins
{

namespace
{
    // A type joins with its table, next to its parameters.
    constexpr const kernels::layout::EditorLayout* layouts[] {
        &DrumSynthKernel::editorLayout,
        &kernels::bitcrusher::Bitcrusher::editorLayout,
        &kernels::effects::Filter::editorLayout,
    };
} // namespace

std::span<const kernels::layout::EditorLayout* const> getEditorLayouts()
{
    return layouts;
}

const kernels::layout::EditorLayout* findEditorLayout (const juce::String& pluginType)
{
    for (const auto* layout : layouts)
        if (pluginType == layout->pluginType)
            return layout;

    return nullptr;
}

} // namespace carve::plugins
