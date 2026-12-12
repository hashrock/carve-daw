#pragma once

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::effects
{

// The 4-band EQ: a low shelf, two peaks and a high shelf, each a second-order
// filter from the Audio EQ Cookbook's formulas.
//
// A band at 0 dB is left out of the signal path rather than run as a filter
// that does nothing, so an EQ with nothing turned up passes its input through
// to the bit. responseDb gives the curve the four bands make, from the same
// coefficients process() runs, for the window's graph.
//
// The ids, properties, ranges and defaults are the ones tracktion's EQ used,
// so a song keeps its settings and its automation; the sound is our own.
class Equaliser
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveEq", .name = "4-Band EQ", .shortName = "EQ" };

    enum Parameter
    {
        lowFreq, lowGain, lowQ,
        midFreq1, midGain1, midQ1,
        midFreq2, midGain2, midQ2,
        highFreq, highGain, highQ
    };
    static const std::array<ParameterInfo, 12> parameters;
    static const layout::EditorLayout editorLayout;

    static constexpr float minFreq = 20.0f, maxFreq = 20000.0f;
    static constexpr float minGain = -20.0f, maxGain = 20.0f;
    static constexpr float minQ = 0.1f, maxQ = 4.0f;
    static constexpr int numBands = 4;

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // The four bands' gain at hz, in dB, for these parameter values.
    static float responseDb (std::span<const float> values, double sampleRate, float hz) noexcept;

    struct Coefficients
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        bool active = false;
    };

private:
    double sampleRate = 44100.0;
    std::array<float, 12> designedFor {};
    bool designed = false;
    Coefficients bands[numBands];
    float z1[numBands][2] {}, z2[numBands][2] {};
};

} // namespace carve::kernels::effects
