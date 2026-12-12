#include "EditorLayouts.h"

#include "DrumSynthKernel.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/effects/Filter.h"
// Dynamics and EQ.
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/limiter/Limiter.h"

namespace carve::plugins
{

namespace
{
    // A type joins with its table, next to its parameters.
    constexpr const kernels::layout::EditorLayout* layouts[] {
        &DrumSynthKernel::editorLayout,
        &kernels::bitcrusher::Bitcrusher::editorLayout,
        &kernels::effects::Filter::editorLayout,
        // Dynamics and EQ.
        &kernels::compressor::Compressor::editorLayout,
        &kernels::buscompressor::BusCompressor::editorLayout,
        &kernels::limiter::Limiter::editorLayout,
        &kernels::effects::Equaliser::editorLayout,
        &kernels::ducker::Ducker::editorLayout,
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
