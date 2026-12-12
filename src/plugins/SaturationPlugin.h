#pragma once

#include "KernelPlugin.h"
#include "kernels/saturation/Saturation.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The gentle sibling of DistortionPlugin: an asymmetric tanh waveshaper for
// warming a sound rather than wrecking it.
//
// Asymmetric because the even harmonics are what read as "tube" -- a
// symmetric clip only ever adds odd ones. The shaper runs at 2x so the
// harmonics it adds above half the sample rate fold back an octave higher
// than they would otherwise, where the halfband filter removes most of them;
// at the drive levels this plugin allows that is enough, and the polyphase
// IIR halfband is cheap (a handful of allpass sections per sample).
//
// Its sound is kernels::saturation. Like the distortion it is a built-in
// type: its settings are plain properties in the .carve and a song opens
// without any plugin scan.
// The sound: carve-core's port of kernels::saturation::Saturation where the build links carve-core,
// the C++ itself where it does not (kernels/plugin/RustPort.h).
using SaturationKernel = kernels::Ported<kernels::saturation::Saturation>;

class SaturationPlugin final : public KernelPlugin<SaturationKernel>
{
public:
    using KernelPlugin::KernelPlugin;

    // The output a freshly inserted one starts at. The shaper is normalised so
    // full scale comes out at full scale, which leaves a track at an ordinary
    // level (-18dBFS RMS) +9.5dB louder at the default drive the moment it is
    // inserted -- a jump nobody asked for, and one that makes any A/B with the
    // bypass a comparison of loudness. This brings that case back to about
    // unity. Applied on insertion only (EditSync), not as the property's
    // default: a saved song that never moved the knob relies on 0dB.
    static constexpr float insertedOutputDb = -9.5f;

    const te::AutomatableParameter::Ptr outputDb = getParameterPtr (kernels::saturation::Saturation::outputDb);
};

} // namespace carve::plugins
