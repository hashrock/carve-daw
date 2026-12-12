#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::effects
{

// A six-stage phaser: the input through a chain of all-pass filters, added
// back to itself. Where the chain has turned the phase half a cycle the two
// cancel, so the sum has notches; a slow sine sweeps the filters, and with
// them the notches, up and down.
//
// Depth is how many octaves the sweep covers, up from 200 Hz. Feedback sends
// some of the chain's output round again, which sharpens the notches into
// the peaks a phaser is known by. The right side's sweep is a quarter cycle
// behind the left's, for width.
//
// The properties are the ones tracktion's phaser stored (depth, rate,
// feedback), so a song keeps its settings; the sound is our own.
class Phaser
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carvePhaser", .name = "Phaser", .shortName = "Phaser" };

    enum Parameter { depth, rate, feedback };
    static const std::array<ParameterInfo, 3> parameters;
    static const layout::EditorLayout editorLayout;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    static constexpr int numStages = 6;

    double sampleRate = 44100.0;
    double phase = 0.0;   // of the left side's sweep, in cycles
    float state[2][numStages] {};
    float last[2] {};     // each side's chain output, fed back
};

} // namespace carve::kernels::effects
