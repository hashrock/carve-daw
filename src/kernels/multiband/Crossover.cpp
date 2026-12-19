#include "Crossover.h"

namespace carve::kernels::multiband
{

namespace
{
    constexpr double glideSeconds = 0.02;
}

BiquadCoefficients butterworthLowPass (double hz, double rate)
{
    const auto w = juce::MathConstants<double>::twoPi
                    * juce::jlimit (10.0, rate * 0.45, hz) / rate;
    const auto cosw = std::cos (w);
    const auto alpha = std::sin (w) / juce::MathConstants<double>::sqrt2;
    const auto a0 = 1.0 + alpha;

    BiquadCoefficients c;
    c.b0 = (1.0 - cosw) * 0.5 / a0;
    c.b1 = (1.0 - cosw) / a0;
    c.b2 = c.b0;
    c.a1 = -2.0 * cosw / a0;
    c.a2 = (1.0 - alpha) / a0;
    return c;
}

BiquadCoefficients butterworthHighPass (double hz, double rate)
{
    const auto w = juce::MathConstants<double>::twoPi
                    * juce::jlimit (10.0, rate * 0.45, hz) / rate;
    const auto cosw = std::cos (w);
    const auto alpha = std::sin (w) / juce::MathConstants<double>::sqrt2;
    const auto a0 = 1.0 + alpha;

    BiquadCoefficients c;
    c.b0 = (1.0 + cosw) * 0.5 / a0;
    c.b1 = -(1.0 + cosw) / a0;
    c.b2 = c.b0;
    c.a1 = -2.0 * cosw / a0;
    c.a2 = (1.0 - alpha) / a0;
    return c;
}

Corners Corners::at (double lowMidHz, double midHighHz, double rate)
{
    return { butterworthLowPass (lowMidHz, rate), butterworthHighPass (lowMidHz, rate),
             butterworthLowPass (midHighHz, rate), butterworthHighPass (midHighHz, rate) };
}

Corners GlidingCorners::next (float lowMidHz, float midHighHz, int numSamples, double rate)
{
    // The upper corner stays clear of the lower one, whatever the knobs say.
    const auto low = (double) lowMidHz;
    const auto high = juce::jmax (low * 1.5, (double) midHighHz);

    if (! started)
    {
        lowMid = low;
        midHigh = high;
        started = true;
    }

    const auto glide = 1.0 - std::exp (-(double) numSamples / (glideSeconds * rate));
    lowMid += (low - lowMid) * glide;
    midHigh += (high - midHigh) * glide;
    return Corners::at (lowMid, midHigh, rate);
}

} // namespace carve::kernels::multiband
