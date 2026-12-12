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

} // namespace carve::kernels::fx
