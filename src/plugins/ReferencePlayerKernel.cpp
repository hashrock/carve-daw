#include "ReferencePlayerKernel.h"

namespace carve::plugins
{

namespace
{
    constexpr double crossfadeSeconds = 0.015;      // A to B and back, without a click
    constexpr double maxMatchDb = 30.0;
} // namespace

const std::array<kernels::ParameterInfo, 0> ReferencePlayerKernel::parameters {};

void ReferencePlayerKernel::prepare (const kernels::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    mixMeter.prepare (spec.sampleRate);
}

void ReferencePlayerKernel::process (const kernels::ProcessBlock& block) noexcept
{
    // An export is the mix.
    if (block.rendering)
        return;

    const auto* live = shared.program.pickUp();
    const int numChannels = juce::jmin (2, block.numChannels);
    const int n = block.numSamples;

    if (numChannels == 0 || n <= 0)
        return;

    auto* const* channels = block.channels;

    // Each run of playback measures the mix afresh -- it may have changed --
    // keeping the last run's figure until this one has one of its own.
    const bool playing = block.playing;

    if (playing && ! wasPlaying)
    {
        if (mixMeter.hasMeasured())
            lastMixLufs = mixMeter.integrated();

        mixMeter.reset();
    }

    wasPlaying = playing;

    const bool reference = playing && live != nullptr && shared.listening.load (std::memory_order_relaxed);

    // The mix is measured while it is what is heard, and only then.
    if (playing && ! reference && mixAmount >= 1.0f)
    {
        const float* in[] { channels[0], channels[numChannels > 1 ? 1 : 0] };
        mixMeter.process (in, numChannels, n);
    }

    const auto mix = mixMeter.hasMeasured() ? mixMeter.integrated() : lastMixLufs;
    shared.mixLufs.store (mix, std::memory_order_relaxed);

    double gainDb = shared.trimDb.load (std::memory_order_relaxed);

    if (live != nullptr && shared.matched.load (std::memory_order_relaxed) && std::isfinite (mix) && std::isfinite (live->lufs))
        gainDb += juce::jlimit (-maxMatchDb, maxMatchDb, mix - live->lufs);

    shared.appliedGainDb.store (gainDb, std::memory_order_relaxed);

    const float target = reference ? 0.0f : 1.0f;

    if (mixAmount >= 1.0f && target >= 1.0f)
        return;   // A, and not on the way back from B

    const auto first = (juce::int64) std::llround ((block.time + shared.timeShift.load (std::memory_order_relaxed)) * sampleRate);

    const auto fadeStep = (float) (1.0 / (crossfadeSeconds * sampleRate));
    const auto gainTarget = juce::Decibels::decibelsToGain (gainDb);
    const auto gainStep = (gainTarget - gainNow) / n;
    const Program::Placed* clip = nullptr;

    for (int i = 0; i < n; ++i)
    {
        mixAmount = target < mixAmount ? juce::jmax (target, mixAmount - fadeStep) : juce::jmin (target, mixAmount + fadeStep);
        gainNow += gainStep;

        // The clip under the playhead; a gap between clips is silence.
        const auto at = first + i;

        if (live != nullptr && (clip == nullptr || at < clip->start || at >= clip->start + clip->length))
        {
            clip = nullptr;

            for (const auto& p : live->placed)
                if (at >= p.start && at < p.start + p.length)
                {
                    clip = &p;
                    break;
                }
        }

        const auto inFile = clip != nullptr ? clip->fileOffset + (at - clip->start) : (juce::int64) -1;
        const bool inside = clip != nullptr && inFile >= 0 && inFile < clip->audio->samples.getNumSamples();

        for (int ch = 0; ch < numChannels; ++ch)
        {
            const auto ref = inside ? clip->audio->samples.getSample (ch, (int) inFile) * (float) gainNow : 0.0f;
            channels[ch][i] = channels[ch][i] * mixAmount + ref * (1.0f - mixAmount);
        }
    }

    gainNow = gainTarget;
}

} // namespace carve::plugins
