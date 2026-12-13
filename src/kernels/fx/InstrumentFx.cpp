#include "InstrumentFx.h"

namespace carve::kernels::fx
{

void BusCompressor::process (float* const* channels, int numChannels, int numSamples, const Settings& s, LevelHistory* history)
{
    const auto attack = std::exp (-1.0f / (float) (juce::jmax (0.05f, s.attackMs) * 0.001 * fs));
    const auto release = std::exp (-1.0f / (float) (juce::jmax (1.0f, s.releaseMs) * 0.001 * fs));
    const auto makeup = juce::Decibels::decibelsToGain (s.makeupDb);
    float peakIn = 0.0f, mostReduction = 0.0f;

    for (int i = 0; i < numSamples; ++i)
    {
        float level = 0.0f;
        for (int ch = 0; ch < numChannels; ++ch)
            level = juce::jmax (level, std::abs (channels[ch][i]));

        peakIn = juce::jmax (peakIn, level);

        const auto inDb = juce::Decibels::gainToDecibels (level, -120.0f);
        const auto wanted = inDb - outputDb (inDb, s.thresholdDb, s.ratio);   // dB of reduction wanted

        // Attack while the reduction grows, release while it shrinks.
        const auto coefficient = wanted > envelopeDb ? attack : release;
        envelopeDb = wanted + coefficient * (envelopeDb - wanted);
        mostReduction = juce::jmax (mostReduction, envelopeDb);

        const auto gain = juce::Decibels::decibelsToGain (-envelopeDb) * makeup;

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto x = channels[ch][i];
            channels[ch][i] = x + s.mix * (x * gain - x);
        }
    }

    lastReductionDb.store (mostReduction, std::memory_order_relaxed);

    if (history != nullptr)
        history->push (juce::Decibels::gainToDecibels (peakIn, -100.0f), mostReduction);
}

//==============================================================================
void BassAmp::prepare (double sampleRate, int maxBlock)
{
    fs = sampleRate;
    blockLimit = juce::jmax (32, maxBlock);
    inner.assign ((size_t) blockLimit * 2, 0.0f);
    upState = {};
    downState = {};
    downDelay = 0.0f;
    dry.assign ((size_t) blockLimit, 0.0f);

    for (auto& f : filters)
        f = {};

    lastSettings = {};
    lastSettings.midHz = -1.0f;   // forces the first coefficients
    level.reset (sampleRate, 0.03);
    driveSmoothed.reset (sampleRate, 0.03);
    level.setCurrentAndTargetValue (1.0f);
    driveSmoothed.setCurrentAndTargetValue (0.0f);
}

namespace
{
    // A cascade of allpass sections over coefficients[from..to), as JUCE's
    // Oversampling2TimesPolyphaseIIR runs them.
    template <size_t N>
    float allpasses (const std::array<float, N>& coefficients, std::array<float, N>& state, size_t from, size_t to,
                     float input) noexcept
    {
        for (auto n = from; n < to; ++n)
        {
            const auto alpha = coefficients[n];
            const auto output = alpha * input + state[n];
            state[n] = input - alpha * output;
            input = output;
        }

        return input;
    }
} // namespace

void BassAmp::up (const float* x, int n) noexcept
{
    constexpr auto direct = upCoefficients.size() - upCoefficients.size() / 2;

    for (int i = 0; i < n; ++i)
    {
        inner[(size_t) i << 1] = allpasses (upCoefficients, upState, 0, direct, x[i]);
        inner[((size_t) i << 1) + 1] = allpasses (upCoefficients, upState, direct, upCoefficients.size(), x[i]);
    }
}

void BassAmp::down (float* x, int n) noexcept
{
    constexpr auto direct = downCoefficients.size() - downCoefficients.size() / 2;

    for (int i = 0; i < n; ++i)
    {
        const auto directOut = allpasses (downCoefficients, downState, 0, direct, inner[(size_t) i << 1]);
        const auto delayedOut = allpasses (downCoefficients, downState, direct, downCoefficients.size(),
                                           inner[((size_t) i << 1) + 1]);
        x[i] = (downDelay + directOut) * 0.5f;
        downDelay = delayedOut;
    }
}

void BassAmp::process (float* samples, int numSamples, const Settings& s)
{
    if (inner.empty())
        return;

    updateFilters (s);
    level.setTargetValue (juce::Decibels::decibelsToGain (s.levelDb));
    driveSmoothed.setTargetValue (s.drive);

    for (int done = 0; done < numSamples;)
    {
        const int n = juce::jmin (numSamples - done, blockLimit);
        auto* x = samples + done;

        // Drive, at twice the rate, with the clean signal blended back.
        if (s.drive > 0.0f || driveSmoothed.isSmoothing())
        {
            std::copy (x, x + n, dry.begin());
            up (x, n);

            // The drive moves once per pair of oversampled samples.
            for (int i = 0; i < 2 * n; i += 2)
            {
                const auto d = driveSmoothed.getNextValue();
                inner[(size_t) i] = shape (inner[(size_t) i], d);
                inner[(size_t) i + 1] = shape (inner[(size_t) i + 1], d);
            }

            down (x, n);

            for (int i = 0; i < n; ++i)
                x[i] = dry[(size_t) i] + s.blend * (x[i] - dry[(size_t) i]);
        }

        // The tone stack, then the level.
        for (auto& f : filters)
            f.process (x, n);

        for (int i = 0; i < n; ++i)
            x[i] *= level.getNextValue();

        done += n;
    }
}

} // namespace carve::kernels::fx
