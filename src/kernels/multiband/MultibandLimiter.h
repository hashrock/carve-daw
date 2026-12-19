#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <span>
#include <vector>

#include "../limiter/Limiter.h"
#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"
#include "Crossover.h"

namespace carve::kernels::multiband
{

// The Multiband Limiter: a limiter of its own on the low, the mid and the
// high band, then one over their sum.
//
// A single limiter turns the whole mix down for whatever is loudest, which
// in most mixes is the kick: every kick dips the vocal and the cymbals with
// it. Held band by band, the kick is caught in the low band and the rest
// stays where it was, so a mix can come up further before it is heard to
// pump. Bands held under their thresholds can still add up past the ceiling,
// so the limiter at the end is what promises it.
//
// Every stage is the Limiter's (kernels/limiter): a look ahead of two
// milliseconds, the gain the running minimum over it, smoothed down fast and
// let go at Release. Two in a row, so the latency it reports is twice that.
class MultibandLimiter
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveMultibandLimiter", .name = "Multiband Limiter", .shortName = "MB Limit" };

    enum Parameter { inputDb, ceilingDb, releaseMs, lowMidHz, midHighHz,
                     lowThresholdDb, midThresholdDb, highThresholdDb, lowGainDb, midGainDb, highGainDb, numParameters };
    static const std::array<ParameterInfo, numParameters> parameters;
    static const layout::EditorLayout editorLayout;

    // The three bands', then the last one's.
    static constexpr int numStages = numBands + 1;

    // How many Shared::listenTo picks from.
    static constexpr int previewBands = numBands;

    struct Shared
    {
        // As MultibandCompressor's: for the window's pictures only.
        std::atomic<int> listenTo { 0 };

        // The most each stage took off in the last block, in positive dB;
        // and the most a band and the last stage took off between them, which
        // the window's meter shows.
        std::atomic<float> stageReductionDb[numStages] { 0.0f, 0.0f, 0.0f, 0.0f };
        std::atomic<float> gainReductionDb { 0.0f };

        // What a picture of listenTo's band shows; of the whole sound, the
        // last stage's.
        float heardReductionDb() const noexcept
        {
            const auto listen = listenTo.load (std::memory_order_relaxed);
            return stageReductionDb[listen == 0 ? numBands : (listen - 1) % numBands].load (std::memory_order_relaxed);
        }
    };

    explicit MultibandLimiter (Shared&);

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

    double latencySamples() const noexcept  { return 2 * lookaheadSamples; }

    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < (size_t) numStages)
            return;
        auto most = 0.0f;
        for (size_t stage = 0; stage < (size_t) numStages; ++stage)
        {
            s.stageReductionDb[stage].store (meters[stage], std::memory_order_relaxed);
            if (stage < (size_t) numBands)
                most = std::max (most, meters[stage]);
        }
        s.gainReductionDb.store (most + meters[(size_t) numBands], std::memory_order_relaxed);
    }

    static std::array<float, numStages> meterValues (const Shared& s) noexcept
    {
        std::array<float, numStages> values {};
        for (size_t stage = 0; stage < values.size(); ++stage)
            values[stage] = s.stageReductionDb[stage].load (std::memory_order_relaxed);
        return values;
    }

    struct PortBridge
    {
        static constexpr size_t numInputs = 1;

        explicit PortBridge (Shared& s) : shared (s)  { publishMeters (shared, std::array<float, numStages> {}); }

        void prepare (const ProcessSpec&) {}
        void before (const ProcessBlock&, std::span<float> inputs, std::span<const double>&) noexcept
        {
            inputs[0] = (float) shared.listenTo.load (std::memory_order_relaxed);
        }
        void after (const ProcessBlock&) noexcept {}

        Shared& shared;
    };

private:
    static constexpr int maxChannels = 2;

    // One limiter: its look ahead, its gain, and the sound it delays.
    struct Stage
    {
        void prepare (int lookahead);

        // Takes a sample of each side and gives back the pair from a look
        // ahead earlier, turned down (or, not `limiting`, only delayed).
        void process (float& left, float& right, float ceiling, float attack, float release, bool limiting) noexcept;

        std::vector<float> delay[maxChannels];
        int position = 0;
        limiter::Limiter::MinWindow window;
        float gain = 1.0f, lowest = 1.0f;
    };

    Shared& shared;
    double sampleRate = 44100.0;
    int lookaheadSamples = 1;
    float attackCoefficient = 1.0f;
    GlidingCorners corners;
    Splitter splitters[maxChannels];
    Stage stages[numStages];
};

} // namespace carve::kernels::multiband
