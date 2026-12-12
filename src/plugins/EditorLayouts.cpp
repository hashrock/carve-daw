#include "EditorLayouts.h"

#include "DrumSynthKernel.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/effects/Filter.h"
// Time and modulation.
#include "kernels/delay/Delay.h"
#include "kernels/effects/Chorus.h"
#include "kernels/effects/Phaser.h"
#include "kernels/effects/Reverb.h"

namespace carve::plugins
{

namespace
{
    // A type joins with its table, next to its parameters.
    constexpr const kernels::layout::EditorLayout* layouts[] {
        &DrumSynthKernel::editorLayout,
        &kernels::bitcrusher::Bitcrusher::editorLayout,
        &kernels::effects::Filter::editorLayout,
        // Time and modulation.
        &kernels::delay::Delay::editorLayout,
        &kernels::effects::Chorus::editorLayout,
        &kernels::effects::Phaser::editorLayout,
        &kernels::effects::Reverb::editorLayout,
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
