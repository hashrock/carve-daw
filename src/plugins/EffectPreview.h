#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/PluginKernel.h"
#include "kernels/plugin/RustPort.h"

// The look-ahead preview's other half (carve-core/docs/README.md, stage 4
// item 14): carve-core renders what an effect hears (sync::CorePreview), and
// this runs the effect over it with the settings its window shows now. A
// preview's own instance of the same kernel the song plays, so what is drawn
// is what would be heard; turning a knob runs only this again, not the render.
namespace carve::plugins
{

// What a preview render keeps (sync::CorePreview): mono, from song sample
// `start` on -- a window around the playhead, not the whole song.
struct PreviewSignals
{
    double sampleRate = 0.0;
    std::int64_t start = 0;
    std::vector<float> input;     // what the effect hears
    std::vector<float> overlay;   // the overlay track's, after its fader; empty for none
    std::vector<float> sidechain; // what its detector hears on a sidechain; empty without one
};

// What an effect's window draws from a preview, decided by its type's row
// (EffectDescriptor::preview).
enum class EffectPreviewKind
{
    none,
    dynamics,   // levels in and out, and the gain reduction, over time
    spectrum    // the spectrogram of what comes out, with an overlay track's
};

class EffectPreviewer
{
public:
    virtual ~EffectPreviewer() = default;

    // Before the first block, with the settings it starts from.
    virtual void prepare (double sampleRate, int maxBlock, std::span<const float> parameters) = 0;

    // One block in place: left and right, `numSamples` each (at most the
    // prepared maxBlock). `sidechain`, if not null, is what a sidechained
    // effect's detector hears instead of its input. The gain reduction the
    // effect reports after the block, in dB (0 for an effect with no such
    // meter).
    virtual float process (std::span<const float> parameters, float* left, float* right, const float* sidechain,
                           int numSamples, double time) = 0;

    // For an effect that works band by band: what process gives back from
    // now on, and whose gain reduction. 0 is the whole sound, 1 the lowest
    // band alone and so on; `before` is that band as it comes in, with
    // nothing taken off. Others ignore it.
    virtual void listenTo (int band, bool before)  { juce::ignoreUnused (band, before); }

    // How far a ducking EQ's band was taken down in the last block, in dB,
    // zero or less; 0 for an effect without any.
    virtual float bandReductionDb (int band) const  { juce::ignoreUnused (band); return 0.0f; }
};

// A previewer for kernel K. `reduction`: the member of K's Shared its gain
// reduction is published in, or nullptr.
template <kernels::PluginKernel K, auto reduction = nullptr>
class KernelPreviewer final : public EffectPreviewer
{
public:
    void prepare (double sampleRate, int maxBlock, std::span<const float> parameters) override
    {
        if constexpr (kernels::hasShared<K>)
            kernel = std::make_unique<K> (shared);
        else
            kernel = std::make_unique<K>();

        kernel->prepare ({ sampleRate, maxBlock, parameters });
    }

    float process (std::span<const float> parameters, float* left, float* right, const float* sidechain,
                   int numSamples, double time) override
    {
        if (kernel == nullptr)
            return 0.0f;

        // The detector's channel follows the two audio ones, as a sidechained
        // effect is handed it in the song.
        constexpr bool takesSidechain = requires (kernels::SharedType<K>& s) { s.useSidechain.store (true); };
        if constexpr (takesSidechain)
            shared.useSidechain.store (sidechain != nullptr, std::memory_order_relaxed);

        float* channels[] { left, right, const_cast<float*> (sidechain) };
        kernels::ProcessBlock block;
        block.channels = channels;
        block.numChannels = takesSidechain && sidechain != nullptr ? 3 : 2;
        block.numSamples = numSamples;
        block.parameters = parameters;
        block.time = time;
        block.playing = true;
        block.rendering = true;
        kernel->process (block);

        if constexpr (hasBands)
            return shared.heardReductionDb();
        else if constexpr (reduction != nullptr)
            return (shared.*reduction).load (std::memory_order_relaxed);
        else
            return 0.0f;
    }

    void listenTo (int band, bool before) override
    {
        if constexpr (hasBands)
            shared.listenTo.store (band == 0 ? 0 : band + (before ? kernels::DescriptionOf<K>::previewBands : 0),
                                   std::memory_order_relaxed);
        else
            juce::ignoreUnused (band, before);
    }

    float bandReductionDb (int band) const override
    {
        if constexpr (requires (kernels::SharedType<K>& s) { s.bandReductionDb[0].load(); })
            return shared.bandReductionDb[band].load (std::memory_order_relaxed);
        else
            return EffectPreviewer::bandReductionDb (band);
    }

private:
    static constexpr bool hasBands = requires (kernels::SharedType<K>& s) { s.listenTo.store (0); };

    [[no_unique_address]] kernels::SharedType<K> shared {};
    std::unique_ptr<K> kernel;
};

// The song's beats, as a preview's window lines up with them: beats are
// quarter notes from the song's start, bars as the song counts them (0-based).
class BeatGrid
{
public:
    virtual ~BeatGrid() = default;

    virtual double beatAt (double seconds) const = 0;
    virtual double secondsAt (double beat) const = 0;

    struct Bar
    {
        int index = 0;
        double startBeat = 0.0;
        double beats = 4.0;
    };
    // The bar beat `beat` is in.
    virtual Bar barAt (double beat) const = 0;
};

// A stretch of the song lined up with its bars: what a dynamics graph shows
// (half a bar, so one kick's transient is wide enough to read) and what an
// EQ's spectrogram shows (a bar). It starts on a boundary (a bar's downbeat,
// or for half bars also its middle), a 32nd note early, so a kick on that
// beat sits just inside the start with a sliver of what came before it. The
// window stays put while the playhead crosses it and jumps to the next one
// when the playhead reaches that one's early start; the windows tile the song.
struct BeatWindow
{
    double fromSeconds = 0.0, toSeconds = 0.0;
    double fromBeat = 0.0, toBeat = 0.0;   // the same, in beats (fromBeat may be below 0)
};

// How early a window starts before its boundary, in beats (a 32nd note).
inline constexpr double dynamicsWindowLeadBeats = 0.125;

// The detector's history: a dynamics graph runs the effect this long before
// what it shows, so its envelope has settled where the picture starts.
inline constexpr double dynamicsWarmUpSeconds = 2.0;

// The steps a dynamics graph's curves are worked out in: a millisecond, so a
// transient's first few milliseconds and an attack's shape show.
inline constexpr double dynamicsStepSeconds = 0.001;

// The window holding the playhead, a bar split in `partsPerBar` (1 or 2).
BeatWindow beatWindowAt (const BeatGrid&, double playheadSeconds, int partsPerBar);

// A dynamics graph's: the half bar holding the playhead.
inline BeatWindow dynamicsWindowAt (const BeatGrid& grid, double playheadSeconds)
{
    return beatWindowAt (grid, playheadSeconds, 2);
}

// Song seconds, [from, to): what a preview's pictures read, or what a
// render covers.
struct PreviewSpan
{
    double from = 0.0, to = 0.0;
    bool within (PreviewSpan outer) const  { return outer.from <= from && to <= outer.to; }
};

// The longest loop a preview holds whole (previewSpanLooping).
inline constexpr double previewLoopSecondsMax = 40.0;

// `spanAt` the playhead, or, while the transport loops over `loop` (empty
// when it does not) with the playhead in it, every playhead the loop takes
// it to. At the loop's end the playhead jumps back to its start, which a
// span around the end alone does not hold: the pictures went blank there
// until a render around the start finished, and again at the end, every
// pass. `spanAt` grows with the playhead, so the loop's two ends bound it.
// A loop longer than previewLoopSecondsMax keeps to the playhead's own span:
// rendering it whole would cost more than a render a pass.
PreviewSpan previewSpanLooping (const std::function<PreviewSpan (double playhead)>& spanAt, double playhead,
                                PreviewSpan loop);

// What a dynamics effect does to a stretch of its input: per step of
// `step` samples, the input's and the output's peak levels and the gain
// reduction, in dB. The effect runs in blocks of at most `step` samples, so
// the gain reduction (which it reports once a block) is one per step too.
struct DynamicsPreview
{
    double sampleRate = 0.0;
    int step = 0;
    double startSeconds = 0.0;   // where its first step is in the song
    std::vector<float> inputDb, outputDb, reductionDb;
};

// The effect over input[from, to) (mono, as many samples as the song), with
// `warmUp` samples before `from` run first so its detector has settled.
// `sidechain`: the same length as `input`, or empty.
DynamicsPreview previewDynamics (EffectPreviewer&, std::span<const float> parameters, double sampleRate,
                                 std::span<const float> input, std::span<const float> sidechain,
                                 std::int64_t from, std::int64_t to, std::int64_t warmUp, int step);

// The effect's output over input[from, to), mono (for its spectrum).
// `sidechain` as previewDynamics takes it. `onBlock`, if any, is called after
// each block of it with where the block starts and how long it is, to read
// the previewer's meters.
std::vector<float> previewOutput (EffectPreviewer&, std::span<const float> parameters, double sampleRate,
                                  std::span<const float> input, std::span<const float> sidechain,
                                  std::int64_t from, std::int64_t to, std::int64_t warmUp,
                                  const std::function<void (std::int64_t at, int numSamples)>& onBlock = nullptr);

// Short spectra across signal[from, to): `frames` of them, centred evenly
// across it (the first half a frame's spacing after `from`), each over
// `windowSize` samples around its centre (Hann, zero padded to a 2 * numBins
// point FFT; silence past the signal's ends). Power per bin, linear, scaled
// so that a full-scale sine is 1 in its bin: frame f's bin b is power[f * numBins + b].
struct Spectrogram
{
    int frames = 0, numBins = 0;
    std::vector<float> power;
};
Spectrogram spectrogram (std::span<const float> signal, std::int64_t from, std::int64_t to, int frames,
                         int windowSize, int numBins);

// Where two sounds are likely to get in each other's way: at the same moment,
// within the stretch of frequency the ear takes as one (an equivalent
// rectangular band; Glasberg and Moore 1990), both are loud and neither is far
// above the other. How much, 0 to 1, per frame and band: frame f's band b is
// amount[f * hz.size() + b], the band centred on hz[b], half a band apart.
//
// A guide, not a verdict: it knows levels and nothing of what is wanted (a
// kick and a bass meant to land as one light up too), takes no account of the
// ear hearing the lows less, and hears both in mono.
struct ClashMap
{
    int frames = 0;
    std::vector<float> hz, amount;
};
ClashMap clashesOf (const Spectrogram&, const Spectrogram&, double binHz);

} // namespace carve::plugins
