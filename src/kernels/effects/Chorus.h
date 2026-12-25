#pragma once

#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::effects
{

// A stereo chorus: each side is the input again a few milliseconds late, the
// delay swept by a slow sine so its pitch wavers against the dry signal.
//
// The two sides' sweeps are offset in phase by Width, so at full width one
// side is ahead when the other is behind and the sound spreads out. The
// delayed signal is read between samples with a cubic, which keeps a slow
// sweep from sounding gritty.
//
// The properties are the ones tracktion's chorus stored (depthMs, speedHz,
// width, mixProportion), so a song keeps its settings; the sound is our own.
class Chorus
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveChorus", .name = "Chorus", .shortName = "Chorus" };

    enum Parameter { depthMs, speedHz, width, mix };
    static const std::array<ParameterInfo, 4> parameters;
    static const layout::EditorLayout editorLayout;
};

} // namespace carve::kernels::effects
