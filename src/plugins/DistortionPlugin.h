#pragma once

#include "KernelPlugin.h"
#include "kernels/distortion/Distortion.h"
#include "kernels/plugin/RustPort.h"

namespace carve::plugins
{

// The one effect on the wish list that tracktion doesn't already ship; its
// sound is kernels::distortion. Being internal, its settings live in the
// .carve as plain properties and a song opens on a machine that has never
// scanned a plugin.
// The sound: carve-core's port of kernels::distortion::Distortion where the build links carve-core,
// the C++ itself where it does not (kernels/plugin/RustPort.h).
using DistortionKernel = kernels::Ported<kernels::distortion::Distortion>;

class DistortionPlugin final : public KernelPlugin<DistortionKernel>
{
public:
    using KernelPlugin::KernelPlugin;

    // The output a freshly inserted one starts at. The shaper is normalised so
    // full scale comes out at full scale, which leaves a track at an ordinary
    // level (-18dBFS RMS) +11.0dB louder at the default drive the moment it is
    // inserted -- a jump nobody asked for, and one that makes any A/B with the
    // bypass a comparison of loudness. This brings that case back to about
    // unity. Applied on insertion only (EditSync), not as the property's
    // default: a saved song that never moved the knob relies on 0dB.
    static constexpr float insertedOutputDb = -11.0f;

    const te::AutomatableParameter::Ptr outputDb = getParameterPtr (kernels::distortion::Distortion::outputDb);
};

} // namespace carve::plugins
