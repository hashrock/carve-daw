#include "EffectPreview.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <juce_dsp/juce_dsp.h>

namespace carve::plugins
{

namespace
{
    // The effects' block: what they are handed in the song, near enough. At
    // most; a dynamics preview runs smaller ones (DynamicsPreview).
    constexpr int maxBlockSize = 256;

    float toDb (float gain)
    {
        return gain > 1.0e-6f ? 20.0f * std::log10 (gain) : -120.0f;
    }

    // Runs the effect over input[start, to): `onBlock` sees each block after
    // it, from `from` on, with its position, its input and its output.
    template <typename OnBlock>
    void runOver (EffectPreviewer& previewer, std::span<const float> parameters, double sampleRate,
                  std::span<const float> input, std::span<const float> sidechain, std::int64_t from,
                  std::int64_t to, std::int64_t warmUp, int blockSize, OnBlock&& onBlock)
    {
        blockSize = std::clamp (blockSize, 1, maxBlockSize);
        const auto length = (std::int64_t) input.size();
        to = std::clamp<std::int64_t> (to, 0, length);
        from = std::clamp<std::int64_t> (from, 0, to);
        const auto start = std::max<std::int64_t> (0, from - warmUp);

        previewer.prepare (sampleRate, blockSize, parameters);

        std::array<float, maxBlockSize> left {}, right {}, side {};
        for (auto at = start; at < to;)
        {
            // Blocks that end on `from`, so none straddles where it counts.
            const auto end = at < from ? std::min (from, at + blockSize) : std::min (to, at + blockSize);
            const auto n = (int) (end - at);
            std::copy_n (input.data() + at, n, left.data());
            std::copy_n (input.data() + at, n, right.data());
            const float* trigger = nullptr;
            if (sidechain.size() == input.size())
            {
                std::copy_n (sidechain.data() + at, n, side.data());
                trigger = side.data();
            }
            const auto reduction = previewer.process (parameters, left.data(), right.data(), trigger, n,
                                                      (double) at / sampleRate);
            if (at >= from)
                onBlock (at, std::span<const float> (input.data() + at, (size_t) n),
                         std::span<const float> (left.data(), (size_t) n), std::span<const float> (right.data(), (size_t) n),
                         reduction);
            at = end;
        }
    }
} // namespace

DynamicsPreview previewDynamics (EffectPreviewer& previewer, std::span<const float> parameters, double sampleRate,
                                 std::span<const float> input, std::span<const float> sidechain,
                                 std::int64_t from, std::int64_t to, std::int64_t warmUp, int step)
{
    DynamicsPreview preview;
    preview.sampleRate = sampleRate;
    preview.step = std::max (1, step);
    preview.startSeconds = (double) std::max<std::int64_t> (0, from) / sampleRate;

    // Peaks over each step; the reduction the most the effect reported in
    // the step (it publishes once a block, the block's most, and a block is
    // never longer than a step).
    float inPeak = 0.0f, outPeak = 0.0f, reduction = 0.0f;
    int filled = 0;
    runOver (previewer, parameters, sampleRate, input, sidechain, from, to, warmUp, preview.step,
             [&] (std::int64_t, std::span<const float> in, std::span<const float> left, std::span<const float> right,
                  float blockReduction)
             {
                 for (size_t i = 0; i < in.size(); ++i)
                 {
                     inPeak = std::max (inPeak, std::abs (in[i]));
                     outPeak = std::max ({ outPeak, std::abs (left[i]), std::abs (right[i]) });
                     reduction = std::max (reduction, std::abs (blockReduction));
                     if (++filled == preview.step)
                     {
                         preview.inputDb.push_back (toDb (inPeak));
                         preview.outputDb.push_back (toDb (outPeak));
                         preview.reductionDb.push_back (reduction);
                         inPeak = outPeak = reduction = 0.0f;
                         filled = 0;
                     }
                 }
             });
    return preview;
}

std::vector<float> previewOutput (EffectPreviewer& previewer, std::span<const float> parameters, double sampleRate,
                                  std::span<const float> input, std::int64_t from, std::int64_t to,
                                  std::int64_t warmUp)
{
    std::vector<float> output;
    runOver (previewer, parameters, sampleRate, input, {}, from, to, warmUp, maxBlockSize,
             [&output] (std::int64_t, std::span<const float>, std::span<const float> left, std::span<const float> right, float)
             {
                 for (size_t i = 0; i < left.size(); ++i)
                     output.push_back (0.5f * (left[i] + right[i]));
             });
    return output;
}

DynamicsWindow dynamicsWindowAt (const BeatGrid& grid, double playheadSeconds)
{
    // A hair, for a boundary computed by division landing either side of
    // the beat it means.
    constexpr double tolerance = 1.0e-9;

    // The next boundary after `beat` (itself one): the bar's middle, or the
    // next bar's start. A bar of an odd number of beats splits on a half
    // beat (3/4 into 1.5 and 1.5), still a half bar each.
    const auto nextBoundary = [&grid] (double beat)
    {
        const auto bar = grid.barAt (beat + tolerance);
        const auto middle = bar.startBeat + 0.5 * bar.beats;
        return beat < middle - tolerance ? middle : bar.startBeat + bar.beats;
    };
    // The 32nd note before `beat`, in seconds at the tempo there.
    const auto leadSeconds = [&grid] (double beat)
    { return grid.secondsAt (beat + dynamicsWindowLeadBeats) - grid.secondsAt (beat); };
    const auto startOf = [&] (double beat) { return grid.secondsAt (beat) - leadSeconds (beat); };

    const auto playhead = std::max (0.0, playheadSeconds);
    const auto beat = grid.beatAt (playhead);
    const auto bar = grid.barAt (beat);
    const auto half = 0.5 * bar.beats;
    auto boundary = bar.startBeat + std::floor ((beat - bar.startBeat) / half + tolerance) * half;
    auto next = nextBoundary (boundary);
    // The playhead is already in the next window's early start.
    if (playhead >= startOf (next))
    {
        boundary = next;
        next = nextBoundary (boundary);
    }

    DynamicsWindow window;
    window.fromSeconds = startOf (boundary);
    window.toSeconds = startOf (next);
    window.fromBeat = boundary - dynamicsWindowLeadBeats;
    window.toBeat = next - dynamicsWindowLeadBeats;
    return window;
}

std::vector<float> averageSpectrumDb (std::span<const float> signal, std::int64_t from, std::int64_t to, int numBins)
{
    const auto order = (int) std::round (std::log2 ((double) numBins)) + 1;
    const auto size = 1 << order;
    std::vector<float> power ((size_t) numBins, 0.0f);

    to = std::clamp<std::int64_t> (to, 0, (std::int64_t) signal.size());
    from = std::clamp<std::int64_t> (from, 0, to);

    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
    std::vector<float> frame ((size_t) size * 2);
    int frames = 0;
    for (auto at = from; at + size <= to; at += size / 2)
    {
        std::fill (frame.begin(), frame.end(), 0.0f);
        std::copy_n (signal.data() + at, size, frame.data());
        window.multiplyWithWindowingTable (frame.data(), (size_t) size);
        fft.performFrequencyOnlyForwardTransform (frame.data(), true);
        for (int b = 0; b < numBins; ++b)
            power[(size_t) b] += frame[(size_t) b] * frame[(size_t) b];
        ++frames;
    }

    // As a sine's level: a full-scale sine reads about 0 dB in its bin
    // (Hann's coherent gain is a half).
    const auto scale = 1.0f / (0.25f * (float) size * (float) size * (float) std::max (1, frames));
    std::vector<float> db ((size_t) numBins);
    for (int b = 0; b < numBins; ++b)
        db[(size_t) b] = 10.0f * std::log10 (std::max (power[(size_t) b] * scale * 4.0f, 1.0e-12f));
    return db;
}

} // namespace carve::plugins
