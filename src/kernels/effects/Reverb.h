#pragma once

#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::effects
{

// A plate-like reverb: four all-passes to smear the input into a wash, then
// an eight-line feedback delay network to make it last.
//
// The network's lines are mixed into each other every pass through a
// Householder matrix, which loses no energy, so how long the tail lasts is
// set by one gain per line, worked out from Room Size as a decay time (RT60).
// Each line also runs through a one-pole low-pass, Damping, so the highs die
// away before the lows as they do in a room. The delay lengths are fixed:
// moving them while sound is in the lines would pitch it, so Room Size is
// heard as length of tail rather than as size of space.
//
// Freeze holds whatever is in the network: no decay, no damping, nothing new
// let in.
//
// The ids and properties are the ones tracktion's reverb used (room size,
// damping, wet and dry level, width, mode), and so are the level scalings
// (the wet level shown is 3x the stored value, the dry 2x), so a song keeps
// its settings; the sound is our own.
class Reverb
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveReverb", .name = "Reverb", .shortName = "Reverb" };

    enum Parameter { roomSize, damping, wetLevel, dryLevel, width, freeze };
    static const std::array<ParameterInfo, 6> parameters;
    static const layout::EditorLayout editorLayout;

    static constexpr double tail = 10.0;   // seconds
};

} // namespace carve::kernels::effects
