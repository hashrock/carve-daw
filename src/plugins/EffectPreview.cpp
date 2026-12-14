#include "EffectPreview.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>

#include <juce_dsp/juce_dsp.h>

namespace carve::plugins
{

namespace
{
    // The effects' block: what they are handed in the song, near enough. At
    // most; a dynamics preview runs smaller ones (DynamicsPreview).
    constexpr int maxBlockSize = 256;

    // An FFT and a Hann window per size, made once per thread: making them
    // costs more than the few frames a spectrum at the playhead takes, and
    // that is worked out as often as the screen is drawn while playing.
    const juce::dsp::FFT& fftOf (int order)
    {
        thread_local std::map<int, std::unique_ptr<juce::dsp::FFT>> made;
        auto& fft = made[order];
        if (fft == nullptr)
            fft = std::make_unique<juce::dsp::FFT> (order);
        return *fft;
    }

    const juce::dsp::WindowingFunction<float>& hannOf (int size)
    {
        thread_local std::map<int, std::unique_ptr<juce::dsp::WindowingFunction<float>>> made;
        auto& window = made[size];
        if (window == nullptr)
            window = std::make_unique<juce::dsp::WindowingFunction<float>> ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
        return *window;
    }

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
    double inPower = 0.0, outPower = 0.0;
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
                     inPower += (double) in[i] * in[i];
                     outPower += 0.5 * ((double) left[i] * left[i] + (double) right[i] * right[i]);
                     if (++filled == preview.step)
                     {
                         preview.inputDb.push_back (toDb (inPeak));
                         preview.outputDb.push_back (toDb (outPeak));
                         preview.reductionDb.push_back (reduction);
                         preview.inputPower.push_back ((float) (inPower / preview.step));
                         preview.outputPower.push_back ((float) (outPower / preview.step));
                         inPeak = outPeak = reduction = 0.0f;
                         inPower = outPower = 0.0;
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

BeatWindow beatWindowAt (const BeatGrid& grid, double playheadSeconds, int partsPerBar)
{
    partsPerBar = std::max (1, partsPerBar);

    // A hair, for a boundary computed by division landing either side of
    // the beat it means.
    constexpr double tolerance = 1.0e-9;

    // The next boundary after `beat` (itself one): the next part of its bar,
    // or the next bar's start. A bar of an odd number of beats splits in
    // halves on a half beat (3/4 into 1.5 and 1.5), still a half bar each.
    const auto nextBoundary = [&grid, partsPerBar] (double beat)
    {
        const auto bar = grid.barAt (beat + tolerance);
        const auto part = bar.beats / partsPerBar;
        const auto index = std::floor ((beat - bar.startBeat) / part + tolerance) + 1.0;
        return index < partsPerBar ? bar.startBeat + index * part : bar.startBeat + bar.beats;
    };
    // The 32nd note before `beat`, in seconds at the tempo there.
    const auto leadSeconds = [&grid] (double beat)
    { return grid.secondsAt (beat + dynamicsWindowLeadBeats) - grid.secondsAt (beat); };
    const auto startOf = [&] (double beat) { return grid.secondsAt (beat) - leadSeconds (beat); };

    const auto playhead = std::max (0.0, playheadSeconds);
    const auto beat = grid.beatAt (playhead);
    const auto bar = grid.barAt (beat);
    const auto part = bar.beats / partsPerBar;
    auto boundary = bar.startBeat + std::floor ((beat - bar.startBeat) / part + tolerance) * part;
    auto next = nextBoundary (boundary);
    // The playhead is already in the next window's early start.
    if (playhead >= startOf (next))
    {
        boundary = next;
        next = nextBoundary (boundary);
    }

    BeatWindow window;
    window.fromSeconds = startOf (boundary);
    window.toSeconds = startOf (next);
    window.fromBeat = boundary - dynamicsWindowLeadBeats;
    window.toBeat = next - dynamicsWindowLeadBeats;
    return window;
}

PreviewSpan previewSpanLooping (const std::function<PreviewSpan (double)>& spanAt, double playhead, PreviewSpan loop)
{
    const auto length = loop.to - loop.from;
    if (length <= 0.0 || length > previewLoopSecondsMax || playhead < loop.from || playhead > loop.to)
        return spanAt (playhead);

    // The loop's end itself, not just before it: the playhead can read
    // there for a moment before the wrap, and a window starts a 32nd before
    // its boundary, so the last moments of the loop read the next one.
    return { spanAt (loop.from).from, spanAt (loop.to).to };
}

std::vector<float> averageSpectrumDb (std::span<const float> signal, std::int64_t from, std::int64_t to, int numBins)
{
    const auto order = (int) std::round (std::log2 ((double) numBins)) + 1;
    const auto size = 1 << order;
    std::vector<float> power ((size_t) numBins, 0.0f);

    to = std::clamp<std::int64_t> (to, 0, (std::int64_t) signal.size());
    from = std::clamp<std::int64_t> (from, 0, to);

    const auto& fft = fftOf (order);
    const auto& window = hannOf (size);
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

Spectrogram spectrogram (std::span<const float> signal, std::int64_t from, std::int64_t to, int frames,
                         int windowSize, int numBins)
{
    Spectrogram out;
    const auto order = (int) std::round (std::log2 ((double) numBins)) + 1;
    const auto size = 1 << order;
    windowSize = std::clamp (windowSize, 2, size);
    out.frames = std::max (0, frames);
    out.numBins = numBins;
    out.power.assign ((size_t) out.frames * (size_t) numBins, 0.0f);
    if (out.frames == 0 || to <= from)
        return out;

    const auto& fft = fftOf (order);
    const auto& window = hannOf (windowSize);
    std::vector<float> frame ((size_t) size * 2);
    const auto length = (std::int64_t) signal.size();
    // As averageSpectrumDb's: a full-scale sine about 0 dB in its bin, for
    // the window's own length.
    const auto scale = 16.0f / ((float) windowSize * (float) windowSize);
    for (int f = 0; f < out.frames; ++f)
    {
        const auto centre = from + (std::int64_t) std::llround ((double) (to - from) * (f + 0.5) / out.frames);
        const auto first = centre - windowSize / 2;
        std::fill (frame.begin(), frame.end(), 0.0f);
        for (int i = 0; i < windowSize; ++i)
            if (const auto at = first + i; at >= 0 && at < length)
                frame[(size_t) i] = signal[(size_t) at];
        window.multiplyWithWindowingTable (frame.data(), (size_t) windowSize);
        fft.performFrequencyOnlyForwardTransform (frame.data(), true);
        auto* row = out.power.data() + (size_t) f * (size_t) numBins;
        for (int b = 0; b < numBins; ++b)
            row[b] = frame[(size_t) b] * frame[(size_t) b] * scale;
    }
    return out;
}

} // namespace carve::plugins
