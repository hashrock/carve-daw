#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "kernels/plugin/PluginKernel.h"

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
};

// What an effect's window draws from a preview, decided by its type's row
// (EffectDescriptor::preview).
enum class EffectPreviewKind
{
    none,
    dynamics,   // levels in and out, and the gain reduction, over time
    spectrum    // the spectra in and out, with an overlay track's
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

        if constexpr (reduction != nullptr)
            return (shared.*reduction).load (std::memory_order_relaxed);
        else
            return 0.0f;
    }

private:
    [[no_unique_address]] kernels::SharedType<K> shared {};
    std::unique_ptr<K> kernel;
};

// What a dynamics effect does to a stretch of its input: per step of
// `step` samples, the input's and the output's peak levels and the gain
// reduction, in dB.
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
std::vector<float> previewOutput (EffectPreviewer&, std::span<const float> parameters, double sampleRate,
                                  std::span<const float> input, std::int64_t from, std::int64_t to,
                                  std::int64_t warmUp);

// The average magnitude spectrum of signal[from, to), in dB, `numBins`
// bins from 0 Hz to half the rate (a 2 * numBins point FFT, Hann
// windowed, half overlapping). numBins a power of two.
std::vector<float> averageSpectrumDb (std::span<const float> signal, std::int64_t from, std::int64_t to, int numBins);

} // namespace carve::plugins
