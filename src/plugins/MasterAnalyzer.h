#pragma once

#include <cmath>

#include <atomic>
#include <memory>

#include "LiveShared.h"
#include "MasterAnalyzerKernel.h"

namespace carve::plugins
{

// What the mastering tools measure: the last thing on the master, after the
// reference player, so it hears exactly what comes out -- the mix in A, the
// reference in B. carve-core plays it while the app listens
// (sync::Listening::monitors), from the Shared LiveShared keeps under `key`;
// this is the windows' handle on it. Never in a render.
//
// The master fader is applied after every effect on the master, so its
// gain is handed in (setMonitorGainDb) and applied to what is measured: the
// readings are post-fader, as the ears get them.
//
// The audio thread measures loudness (momentary, short-term, integrated, LRA),
// true peak, sample peak, correlation and balance, and keeps the last few
// thousand samples and the last minute of loudness in rings that the
// Analyzer window draws from. Nothing is allocated or locked. The measuring
// is MasterAnalyzerKernel's; this is what the window reads it through.
class MasterAnalyzer
{
public:
    explicit MasterAnalyzer (const juce::String& key) : shared (LiveShared::obtain<MasterAnalyzerKernel> (key)) {}

    // The rate carve-core plays at: what the readings are in.
    void setSampleRate (double rate)  { sampleRate.store (rate, std::memory_order_relaxed); }

    void setMonitorGainDb (float db)  { getShared().monitorGain.store (juce::Decibels::decibelsToGain (db), std::memory_order_relaxed); }

    // Starts the integrated loudness, the range and the peaks over. Playback
    // starting does too, if resetOnPlay.
    void requestReset()                     { getShared().resetRequested.store (true, std::memory_order_relaxed); }
    void setResetOnPlay (bool shouldReset)  { getShared().resetOnPlay.store (shouldReset, std::memory_order_relaxed); }

    struct Readings
    {
        double momentary = -INFINITY, shortTerm = -INFINITY, integrated = -INFINITY, range = 0.0;
        double truePeakDb = -INFINITY;          // since the reset
        double samplePeakDb[2] { -INFINITY, -INFINITY };   // the last block's, per channel
        double correlation = 1.0;               // -1 .. +1, over the last 300ms
        double balance = 0.0;                   // -1 left .. +1 right
        double sampleRate = 48000.0;
    };

    Readings getReadings() const
    {
        const auto& s = getShared();
        Readings r;
        r.momentary = s.momentary.load (std::memory_order_relaxed);
        r.shortTerm = s.shortTerm.load (std::memory_order_relaxed);
        r.integrated = s.integrated.load (std::memory_order_relaxed);
        r.range = s.range.load (std::memory_order_relaxed);
        r.truePeakDb = s.truePeak.load (std::memory_order_relaxed);
        r.samplePeakDb[0] = s.samplePeak[0].load (std::memory_order_relaxed);
        r.samplePeakDb[1] = s.samplePeak[1].load (std::memory_order_relaxed);
        r.correlation = s.correlation.load (std::memory_order_relaxed);
        r.balance = s.balance.load (std::memory_order_relaxed);
        r.sampleRate = sampleRate.load (std::memory_order_relaxed);
        return r;
    }

    // The last samples heard, newest last, as left and right; `count` up to
    // ringSize. Read while being written: a torn read is a frame drawn a
    // block late.
    static constexpr int ringSize = MasterAnalyzerKernel::ringSize;

    void copyRecentSamples (float* left, float* right, int count) const
    {
        const auto& s = getShared();
        count = juce::jmin (count, ringSize);
        const int end = s.ringWrite.load (std::memory_order_acquire);

        for (int i = 0; i < count; ++i)
        {
            const int at = (end - count + i + ringSize) % ringSize;
            left[i] = s.ring[0][(size_t) at].load (std::memory_order_relaxed);
            right[i] = s.ring[1][(size_t) at].load (std::memory_order_relaxed);
        }
    }

    // The last minute of loudness, one entry every 100ms, newest last.
    static constexpr int historySize = MasterAnalyzerKernel::historySize;

    void copyHistory (float* momentary, float* shortTerm, int count) const
    {
        const auto& s = getShared();
        count = juce::jmin (count, historySize);
        const int end = s.historyWrite.load (std::memory_order_acquire);

        for (int i = 0; i < count; ++i)
        {
            const int at = (end - count + i + historySize) % historySize;
            momentary[i] = s.history[0][(size_t) at].load (std::memory_order_relaxed);
            shortTerm[i] = s.history[1][(size_t) at].load (std::memory_order_relaxed);
        }
    }

private:
    std::shared_ptr<MasterAnalyzerKernel::Shared> shared;
    std::atomic<double> sampleRate { 48000.0 };

    MasterAnalyzerKernel::Shared& getShared() const  { return *shared; }

    JUCE_DECLARE_NON_COPYABLE (MasterAnalyzer)
};

} // namespace carve::plugins
