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

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    double tailSeconds() const noexcept  { return 10.0; }

private:
    static constexpr int numLines = 8;
    static constexpr int numDiffusers = 4;

    struct Delay
    {
        std::vector<float> samples;
        int at = 0;

        float read() const noexcept  { return samples[(size_t) at]; }
        void write (float x) noexcept
        {
            samples[(size_t) at] = x;
            at = at + 1 == (int) samples.size() ? 0 : at + 1;
        }
    };

    double sampleRate = 44100.0;
    Delay lines[numLines];
    Delay diffusers[numDiffusers];
    float lowpass[numLines] {};
};

} // namespace carve::kernels::effects
