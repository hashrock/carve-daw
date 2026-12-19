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
                                  std::span<const float> input, std::span<const float> sidechain,
                                  std::int64_t from, std::int64_t to, std::int64_t warmUp,
                                  const std::function<void (std::int64_t, int)>& onBlock)
{
    std::vector<float> output;
    runOver (previewer, parameters, sampleRate, input, sidechain, from, to, warmUp, maxBlockSize,
             [&] (std::int64_t at, std::span<const float>, std::span<const float> left, std::span<const float> right, float)
             {
                 if (onBlock != nullptr)
                     onBlock (at, (int) left.size());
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
    // As a sine's level: a full-scale sine reads about 0 dB in its bin
    // (Hann's coherent gain is a half), for the window's own length.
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

namespace
{
    // What the clash map goes by. Quieter than this is no trouble to
    // anything; nor is what is this far under the loudest its own sound has
    // here, a tail or a faint harmonic.
    constexpr float clashFloorDb = -50.0f, clashUnderLoudestDb = 24.0f;
    // Over the floor by this, a sound counts in full.
    constexpr float clashFadeDb = 12.0f;
    // As near in level as this they clash in full; this far apart the louder
    // simply covers the other, and not at all.
    constexpr float clashNearDb = 3.0f, clashFarDb = 12.0f;

    constexpr double clashLowestHz = 30.0, clashHighestHz = 14000.0, clashBandsPerErb = 2.0;

    double erbNumberOf (double hz)  { return 21.4 * std::log10 (1.0 + 0.00437 * hz); }
    double hzOfErbNumber (double n)  { return (std::pow (10.0, n / 21.4) - 1.0) / 0.00437; }

    float smoothStep (float from, float to, float x)
    {
        const auto t = std::clamp ((x - from) / (to - from), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }
} // namespace

ClashMap clashesOf (const Spectrogram& one, const Spectrogram& other, double binHz)
{
    ClashMap map;
    if (one.frames == 0 || one.frames != other.frames || one.numBins != other.numBins || one.numBins < 2 || binHz <= 0.0)
        return map;

    struct Band { int first = 0, last = 0; };
    std::vector<Band> bands;
    for (auto n = erbNumberOf (clashLowestHz); n <= erbNumberOf (clashHighestHz); n += 1.0 / clashBandsPerErb)
    {
        const auto bin = [&] (double hz) { return std::clamp ((int) std::lround (hz / binHz), 0, one.numBins - 1); };
        if (hzOfErbNumber (n + 0.5) >= binHz * one.numBins)
            break;
        map.hz.push_back ((float) hzOfErbNumber (n));
        bands.push_back ({ bin (hzOfErbNumber (n - 0.5)), bin (hzOfErbNumber (n + 0.5)) });
    }
    map.frames = one.frames;

    // Each band's level, a sine's as its own (Hann's lobe spreads it over
    // bins that add up to 1.5 of it).
    const auto levelsOf = [&] (const Spectrogram& s)
    {
        std::vector<float> levels;
        levels.reserve ((size_t) s.frames * bands.size());
        for (int f = 0; f < s.frames; ++f)
            for (const auto& band : bands)
            {
                const auto* row = s.power.data() + (size_t) f * (size_t) s.numBins;
                double power = 0.0;
                for (int b = band.first; b <= band.last; ++b)
                    power += row[b];
                levels.push_back (power > 1.0e-12 ? (float) (10.0 * std::log10 (power / 1.5)) : -120.0f);
            }
        return levels;
    };
    const auto a = levelsOf (one), b = levelsOf (other);
    const auto floorOf = [] (const std::vector<float>& levels)
    { return std::max (clashFloorDb, *std::max_element (levels.begin(), levels.end()) - clashUnderLoudestDb); };
    const auto floorA = floorOf (a), floorB = floorOf (b);

    // Which is the louder is asked of the stretch around a band: on the edge
    // of one, a sound that covers the other there looks as quiet as it.
    const auto around = [&] (const std::vector<float>& levels, size_t i)
    {
        const auto at = i % bands.size();
        auto most = levels[i];
        if (at > 0)
            most = std::max (most, levels[i - 1]);
        if (at + 1 < bands.size())
            most = std::max (most, levels[i + 1]);
        return most;
    };

    map.amount.reserve (a.size());
    for (size_t i = 0; i < a.size(); ++i)
        map.amount.push_back (smoothStep (floorA, floorA + clashFadeDb, a[i]) * smoothStep (floorB, floorB + clashFadeDb, b[i])
                              * (1.0f - smoothStep (clashNearDb, clashFarDb, std::abs (around (a, i) - around (b, i)))));
    return map;
}

} // namespace carve::plugins
