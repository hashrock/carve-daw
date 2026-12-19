#pragma once

#include <array>

#include "../plugin/PluginKernel.h"

namespace carve::kernels::multiband
{

// Splitting a sound into a low, a mid and a high band that add back up: what
// Overtop, the Multiband Compressor and the Multiband Limiter stand on.
// carve-core/src/effects/crossover.rs is its port, line for line.

inline constexpr int numBands = 3;

// Transposed direct form II: one multiply-add per coefficient and no state
// shuffling, and it keeps its poise at the low corner frequencies the
// bottom crossover sits at.
struct BiquadCoefficients
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
};

struct BiquadState
{
    double process (const BiquadCoefficients& c, double x) noexcept
    {
        const auto y = c.b0 * x + z1;
        z1 = c.b1 * x - c.a1 * y + z2;
        z2 = c.b2 * x - c.a2 * y;
        return y;
    }

    double z1 = 0.0, z2 = 0.0;
};

// One Butterworth section; two in series make one half of an LR4 crossover.
BiquadCoefficients butterworthLowPass (double hz, double rate);
BiquadCoefficients butterworthHighPass (double hz, double rate);

// Linkwitz-Riley 4th order is two identical Butterworth sections in
// series, which is the whole reason it sums flat: each half of a crossover
// is the square of a filter whose -3dB points meet, so the pair adds up to
// -6dB in phase at the corner instead of a bump or a dip.
struct LinkwitzRiley
{
    double process (const BiquadCoefficients& c, double x) noexcept
    {
        return second.process (c, first.process (c, x));
    }

    BiquadState first, second;
};

// The two corners' filters, for a block.
struct Corners
{
    static Corners at (double lowMidHz, double midHighHz, double rate);

    BiquadCoefficients lowPassBass, highPassBass, lowPassSplit, highPassSplit;
};

// Everything one channel needs to be split into three: the two crossovers,
// plus the pair that puts the high band through the low crossover's
// allpass so it arrives in step with the other two.
struct Splitter
{
    std::array<double, numBands> split (const Corners& c, double x) noexcept
    {
        // Split the top off first, then the bottom out of what is left.
        const auto lowMid = lowOfSplit.process (c.lowPassSplit, x);
        const auto high = highOfSplit.process (c.highPassSplit, x);

        const auto low = lowOfBass.process (c.lowPassBass, lowMid);
        const auto mid = highOfBass.process (c.highPassBass, lowMid);

        // The high band has been through one crossover and the other two
        // through both, so it goes through the low crossover as well --
        // its two halves summed, which is an allpass. Without this the
        // three do not add back up.
        const auto alignedLow = alignLow.process (c.lowPassBass, high);
        const auto alignedTop = alignHigh.process (c.highPassBass, high);
        return { low, mid, alignedLow + alignedTop };
    }

    LinkwitzRiley lowOfSplit, highOfSplit;   // at the mid/high corner
    LinkwitzRiley lowOfBass, highOfBass;     // the low/mid corner, on what is left
    LinkwitzRiley alignLow, alignHigh;       // the same corner, summed, as an allpass
};

// The corners following their knobs rather than jumping to them: a biquad
// handed brand new coefficients mid-note clicks. They start where the knobs
// are, at the first block, and glide in time, not in blocks, so a render in
// other block sizes sweeps alike.
class GlidingCorners
{
public:
    Corners next (float lowMidHz, float midHighHz, int numSamples, double rate);

private:
    double lowMid = 0.0, midHigh = 0.0;
    bool started = false;
};

} // namespace carve::kernels::multiband
