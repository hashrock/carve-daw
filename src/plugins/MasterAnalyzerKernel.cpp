#include "MasterAnalyzerKernel.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace carve::plugins
{

const std::array<kernels::ParameterInfo, 0> MasterAnalyzerKernel::parameters {};

MasterAnalyzerKernel::Shared::Shared()
{
    for (auto& p : samplePeak)
        p.store (-INFINITY, std::memory_order_relaxed);

    for (auto& channel : ring)
        for (auto& v : channel)
            v.store (0.0f, std::memory_order_relaxed);

    for (auto& channel : history)
        for (auto& v : channel)
            v.store (-INFINITY, std::memory_order_relaxed);
}

void MasterAnalyzerKernel::prepare (const kernels::ProcessSpec& spec)
{
    loudness.prepare (spec.sampleRate);
    truePeak.reset();

    // Correlation over roughly the last 300ms.
    decay = std::exp (-1.0 / (0.3 * spec.sampleRate));
}

void MasterAnalyzerKernel::process (const kernels::ProcessBlock& block) noexcept
{
    // Never in a render: it measures what is heard.
    if (block.rendering)
        return;

    const int numChannels = juce::jmin (2, block.numChannels);

    if (numChannels == 0)
        return;

    const bool playing = block.playing;

    if (shared.resetRequested.exchange (false, std::memory_order_relaxed)
         || (playing && ! wasPlaying && shared.resetOnPlay.load (std::memory_order_relaxed)))
    {
        loudness.reset();
        truePeak.reset();
        lastStep = 0;
        shared.integrated.store (-INFINITY, std::memory_order_relaxed);
        shared.range.store (0.0, std::memory_order_relaxed);
        shared.truePeak.store (-INFINITY, std::memory_order_relaxed);
    }

    wasPlaying = playing;

    const auto gain = shared.monitorGain.load (std::memory_order_relaxed);

    for (int done = 0; done < block.numSamples;)
    {
        const int n = juce::jmin ((int) scratchL.size(), block.numSamples - done);
        const auto* inL = block.channels[0] + done;
        const auto* inR = block.channels[numChannels > 1 ? 1 : 0] + done;

        float peakL = 0.0f, peakR = 0.0f;
        int write = shared.ringWrite.load (std::memory_order_relaxed);

        for (int i = 0; i < n; ++i)
        {
            const auto l = inL[i] * gain, r = inR[i] * gain;
            scratchL[(size_t) i] = l;
            scratchR[(size_t) i] = r;
            peakL = juce::jmax (peakL, std::abs (l));
            peakR = juce::jmax (peakR, std::abs (r));

            sumLR = sumLR * decay + (double) l * r;
            sumLL = sumLL * decay + (double) l * l;
            sumRR = sumRR * decay + (double) r * r;

            shared.ring[0][(size_t) write].store (l, std::memory_order_relaxed);
            shared.ring[1][(size_t) write].store (r, std::memory_order_relaxed);
            write = (write + 1) % ringSize;
        }

        shared.ringWrite.store (write, std::memory_order_release);

        shared.samplePeak[0].store (juce::Decibels::gainToDecibels ((double) peakL, -200.0), std::memory_order_relaxed);
        shared.samplePeak[1].store (juce::Decibels::gainToDecibels ((double) peakR, -200.0), std::memory_order_relaxed);

        const auto energy = std::sqrt (sumLL * sumRR);
        shared.correlation.store (energy > 1.0e-12 ? sumLR / energy : 1.0, std::memory_order_relaxed);
        shared.balance.store (sumLL + sumRR > 1.0e-12 ? (std::sqrt (sumRR) - std::sqrt (sumLL)) / (std::sqrt (sumRR) + std::sqrt (sumLL)) : 0.0,
                              std::memory_order_relaxed);

        // Loudness and peaks only from what is played: a stopped transport's
        // silence would drag the integrated figure down.
        if (playing)
        {
            const float* channels[] { scratchL.data(), scratchR.data() };
            loudness.process (channels, 2, n);
            truePeak.process (channels, 2, n);

            if (const auto step = loudness.getStepsTaken(); step != lastStep)
            {
                lastStep = step;
                const int h = shared.historyWrite.load (std::memory_order_relaxed);
                shared.history[0][(size_t) h].store ((float) loudness.momentary(), std::memory_order_relaxed);
                shared.history[1][(size_t) h].store ((float) loudness.shortTerm(), std::memory_order_relaxed);
                shared.historyWrite.store ((h + 1) % historySize, std::memory_order_release);

                shared.momentary.store (loudness.momentary(), std::memory_order_relaxed);
                shared.shortTerm.store (loudness.shortTerm(), std::memory_order_relaxed);
                shared.integrated.store (loudness.integrated(), std::memory_order_relaxed);
                shared.range.store (loudness.loudnessRange(), std::memory_order_relaxed);
            }

            shared.truePeak.store (truePeak.getPeakDb(), std::memory_order_relaxed);
        }

        done += n;
    }
}

} // namespace carve::plugins
