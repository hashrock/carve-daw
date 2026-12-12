#pragma once

#include <array>
#include <atomic>
#include <cmath>

#include "Loudness.h"
#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// MasterAnalyzerPlugin's measuring as a kernel (kernels/plugin/PluginKernel.h).
// The audio passes through untouched; what is measured is published to
// Shared, which the Analyzer window reads, and outlives a reset.
class MasterAnalyzerKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveMasterAnalyzer", .name = "Master Analyzer",
                                                .shortName = "Analyzer" };

    static const std::array<kernels::ParameterInfo, 0> parameters;

    static constexpr int ringSize = 16384;
    static constexpr int historySize = 600;

    // Written by the audio thread, read by the window; nothing is locked.
    struct Shared
    {
        Shared();

        // From the message thread.
        std::atomic<float> monitorGain { 1.0f };
        std::atomic<bool> resetRequested { false }, resetOnPlay { true };

        // Published readings.
        std::atomic<double> momentary { -INFINITY }, shortTerm { -INFINITY }, integrated { -INFINITY },
                            range { 0.0 }, truePeak { -INFINITY }, correlation { 1.0 }, balance { 0.0 };
        std::array<std::atomic<double>, 2> samplePeak;

        // The last samples heard and the last minute of loudness (one entry
        // every 100ms), each written round and round.
        std::array<std::array<std::atomic<float>, ringSize>, 2> ring;
        std::atomic<int> ringWrite { 0 };
        std::array<std::array<std::atomic<float>, historySize>, 2> history;
        std::atomic<int> historyWrite { 0 };
    };

    explicit MasterAnalyzerKernel (Shared& s) : shared (s) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    LoudnessMeter loudness;
    TruePeakMeter truePeak;
    long long lastStep = 0;
    bool wasPlaying = false;
    double sumLR = 0.0, sumLL = 0.0, sumRR = 0.0, decay = 0.999;
    std::array<float, 4096> scratchL {}, scratchR {};
};

} // namespace carve::plugins
