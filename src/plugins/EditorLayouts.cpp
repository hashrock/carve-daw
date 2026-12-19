#include "EditorLayouts.h"

#include "DrumSynthKernel.h"
#include "kernels/bitcrusher/Bitcrusher.h"
#include "kernels/effects/Filter.h"
// Tone.
#include "kernels/distortion/Distortion.h"
#include "kernels/overtop/Overtop.h"
#include "kernels/saturation/Saturation.h"
#include "kernels/stereoimager/StereoImager.h"
// Time and modulation.
#include "kernels/delay/Delay.h"
#include "kernels/effects/Chorus.h"
#include "kernels/effects/Phaser.h"
#include "kernels/effects/Reverb.h"
#include "kernels/pitchshifter/PitchShifter.h"
// Dynamics and EQ.
#include "kernels/buscompressor/BusCompressor.h"
#include "kernels/compressor/Compressor.h"
#include "kernels/multiband/MultibandCompressor.h"
#include "kernels/multiband/MultibandLimiter.h"
#include "kernels/ducker/Ducker.h"
#include "kernels/effects/Equaliser.h"
#include "kernels/limiter/Limiter.h"
// Instruments.
#include "kernels/breakslicer/BreakSlicer.h"
#include "kernels/sampler/Sampler.h"
#include "kernels/slate/Slate.h"
#include "kernels/wavetable/WavetableKernel.h"
#include "GabberKickKernel.h"
#include "AcousticDrumsKernel.h"
#include "ElectricBassKernel.h"
#include "PianoKernel.h"
#include "BassModelKernel.h"
#include "SoundFontKernel.h"
#include "UtauKernel.h"
#include "VocalModelKernel.h"

namespace carve::plugins
{

namespace
{
    // A type joins with its table, next to its parameters.
    constexpr const kernels::layout::EditorLayout* layouts[] {
        &DrumSynthKernel::editorLayout,
        &kernels::bitcrusher::Bitcrusher::editorLayout,
        &kernels::effects::Filter::editorLayout,
        // Tone.
        &kernels::distortion::Distortion::editorLayout,
        &kernels::saturation::Saturation::editorLayout,
        &kernels::overtop::Overtop::editorLayout,
        &kernels::stereoimager::StereoImager::editorLayout,
        // Time and modulation.
        &kernels::delay::Delay::editorLayout,
        &kernels::effects::Chorus::editorLayout,
        &kernels::effects::Phaser::editorLayout,
        &kernels::effects::Reverb::editorLayout,
        &kernels::pitchshifter::PitchShifter::editorLayout,
        // Dynamics and EQ.
        &kernels::compressor::Compressor::editorLayout,
        &kernels::buscompressor::BusCompressor::editorLayout,
        &kernels::limiter::Limiter::editorLayout,
        &kernels::multiband::MultibandCompressor::editorLayout,
        &kernels::multiband::MultibandLimiter::editorLayout,
        &kernels::effects::Equaliser::editorLayout,
        &kernels::ducker::Ducker::editorLayout,
        // Instruments.
        &kernels::wt::WavetableKernel::editorLayout,
        &kernels::slate::Slate::editorLayout,
        &GabberKickKernel::editorLayout,
        &ElectricBassKernel::editorLayout,
        &AcousticDrumsKernel::editorLayout,
        &PianoKernel::editorLayout,
        &BassModelKernel::editorLayout,
        &kernels::sampler::Sampler::editorLayout,
        &soundfont::SoundFontKernel::editorLayout,
        &kernels::breakslicer::BreakSlicer::editorLayout,
        &UtauKernel::editorLayout,
        &VocalModelKernel::editorLayout,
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
