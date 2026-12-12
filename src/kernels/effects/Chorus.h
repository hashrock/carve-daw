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

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    double sampleRate = 44100.0;
    std::vector<float> lines[2];
    int writeAt = 0;
    double phase = 0.0;   // of the left side's sweep, in cycles
};

} // namespace carve::kernels::effects
