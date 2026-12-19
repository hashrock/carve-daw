#pragma once

#include <array>
#include <atomic>
#include <span>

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
//
// A band can also duck: with a track on the sidechain (a kick under the
// bass's EQ), the band goes down by up to its range while that track sounds
// there, and comes back after it. Its detector hears the track through a
// filter of the band's own shape, so a kick's click does not move a band
// meant for its thump. The ducking is a second filter behind the band's, a
// state variable one whose gain can move every sample without a click or any
// delay; while it takes nothing off, or with no track on the sidechain, the
// sound is the plain EQ's to the bit.
class Equaliser
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveEq", .name = "4-Band EQ", .shortName = "EQ" };

    enum Parameter
    {
        lowFreq, lowGain, lowQ,
        midFreq1, midGain1, midQ1,
        midFreq2, midGain2, midQ2,
        highFreq, highGain, highQ,
        // Each band's ducking (duckParameter), then the timing they share:
        // there is one track they all duck under. After the rest, so a song
        // from before them reads as it did.
        firstDuckParameter,
        duckAttack = firstDuckParameter + 4 * 3, duckRelease, numParameters
    };
    enum DuckParameter { duckOn, duckRange, duckThreshold };
    static constexpr int duckParameter (int band, DuckParameter p)  { return firstDuckParameter + band * 3 + p; }

    static const std::array<ParameterInfo, numParameters> parameters;
    static const layout::EditorLayout editorLayout;

    static constexpr float minFreq = 20.0f, maxFreq = 20000.0f;
    static constexpr float minGain = -20.0f, maxGain = 20.0f;
    static constexpr float minQ = 0.1f, maxQ = 4.0f;
    static constexpr int numBands = 4;
    static constexpr float deepestRange = -24.0f;

    // A band is down while a sound of the other track is near its own peak
    // there: all the way within the first of these under that, not at all
    // past the second. Against that rather than a fixed level, because a
    // level that lets go of one kick's tail holds another's to the next beat
    // and misses a third, and is another for every place a band is moved to.
    static constexpr double fullWithinDb = 3.0, goneByDb = 12.0;
    // A sound is a new one, with a peak of its own, once it has risen by this
    // from where the last had sunk to: a quiet note after a loud one is
    // ducked under as well.
    static constexpr double newByDb = 6.0;
    // But one whose peak is this far under the loudest there lately counts
    // for less, and past the second for nothing: what little a hi-hat has in
    // a kick's band. The threshold says what is too quiet to mind at all.
    static constexpr double faintFromDb = 18.0, faintByDb = 30.0;

    struct Shared
    {
        // Set from the song (plugins::setSidechainTrigger): a sidechain source
        // is wired into the trigger channel.
        std::atomic<bool> useSidechain { false };

        // The most each band was ducked in the last block, in dB, zero or less.
        std::atomic<float> bandReductionDb[numBands] { 0.0f, 0.0f, 0.0f, 0.0f };
    };

    explicit Equaliser (Shared& s) : shared (s)  {}

    // For the port (kernels/plugin/RustPort.h), as carve-core/src/effects/
    // equaliser.rs numbers them.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() >= (size_t) numBands)
            for (size_t band = 0; band < (size_t) numBands; ++band)
                s.bandReductionDb[band].store (meters[band], std::memory_order_relaxed);
    }

    static std::array<float, numBands> meterValues (const Shared& s) noexcept
    {
        std::array<float, numBands> values {};
        for (size_t band = 0; band < (size_t) numBands; ++band)
            values[band] = s.bandReductionDb[band].load (std::memory_order_relaxed);
        return values;
    }

    struct PortBridge
    {
        static constexpr size_t numInputs = 1;

        explicit PortBridge (Shared& s) : shared (s)  {}
        void prepare (const ProcessSpec&)  { publishMeters (shared, std::array<float, numBands> {}); }
        void before (const ProcessBlock&, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = shared.useSidechain.load (std::memory_order_relaxed) ? 1.0f : 0.0f;
        }
        void after (const ProcessBlock&) noexcept {}

        Shared& shared;
    };

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    // The four bands' gain at hz, in dB, for these parameter values.
    static float responseDb (std::span<const float> values, double sampleRate, float hz) noexcept;

    // What ducking one band by `amountDb` (zero or less) adds to that at hz.
    static float duckResponseDb (std::span<const float> values, int band, float amountDb, double sampleRate, float hz) noexcept;

    struct Coefficients
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        bool active = false;
    };

private:
    void duck (int band, const ProcessBlock&, const float* trigger) noexcept;

    Shared& shared;
    double sampleRate = 44100.0;
    std::array<float, 12> designedFor {};
    bool designed = false;
    Coefficients bands[numBands];
    float z1[numBands][2] {}, z2[numBands][2] {};

    // A band's ducking: the detector's filter, its envelope, the
    // peak of the sound it is hearing and the lowest since, and the loudest
    // there has lately been (powers),
    // how far down the band is (dB, zero or more), and the filter that takes
    // it there, a channel each.
    struct Duck
    {
        bool running = false;
        double heard1[2] {}, heard2[2] {}, envelope = 0.0, peak = 0.0, lowest = 0.0, loudest = 0.0, reduction = 0.0;
        double s1[2] {}, s2[2] {};
    };
    Duck ducks[numBands];
};

} // namespace carve::kernels::effects
