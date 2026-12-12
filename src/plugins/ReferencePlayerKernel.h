#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

#include "Loudness.h"
#include "kernels/plugin/Exchange.h"
#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// ReferencePlayerPlugin's playing side as a kernel
// (kernels/plugin/PluginKernel.h): passes the mix through and measures it, or
// plays the reference clips the plugin loaded instead, crossfading between
// the two and matching their loudness. What it plays comes in through Shared
// (built on the plugin's loader thread); what it measures goes out there.
class ReferencePlayerKernel
{
public:
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveReferencePlayer", .name = "Reference Player",
                                                .shortName = "Ref" };

    static const std::array<kernels::ParameterInfo, 0> parameters;

    // The reference's long-term average spectrum: power per FFT bin, in dB,
    // as recorded.
    struct Spectrum
    {
        int fftOrder = 13;
        double sampleRate = 48000.0;
        std::vector<float> db;   // fftSize / 2 + 1 bins
    };

    // One file, read and brought to the device's rate.
    struct Audio
    {
        juce::File file;
        double sampleRate = 0.0;
        juce::AudioBuffer<float> samples;   // at sampleRate, two channels
    };

    // One clip of a reference track, in seconds: where it sits in the song,
    // how long, and where in its file it starts.
    struct Clip
    {
        juce::File file;
        double start = 0.0, length = 0.0, fileOffset = 0.0;

        bool operator== (const Clip& o) const
        {
            return file == o.file && std::abs (start - o.start) < 1.0e-6 && std::abs (length - o.length) < 1.0e-6
                    && std::abs (fileOffset - o.fileOffset) < 1.0e-6;
        }
    };

    // What the audio thread plays: the clips in samples, each with its file.
    struct Program
    {
        struct Placed
        {
            juce::int64 start = 0, length = 0, fileOffset = 0;
            std::shared_ptr<const Audio> audio;
        };

        std::vector<Clip> clips;   // as asked for, to tell whether it is stale
        double sampleRate = 0.0;
        std::vector<Placed> placed;   // by start
        double lufs = -INFINITY;
        std::shared_ptr<const Spectrum> spectrum;
    };

    struct Shared
    {
        // From the message thread.
        std::atomic<float> trimDb { 0.0f };
        std::atomic<double> timeShift { 0.0 };
        std::atomic<bool> matched { true }, listening { false };

        // From the loader thread.
        kernels::Exchange<Program> program;

        // From the audio thread.
        std::atomic<double> mixLufs { -INFINITY }, appliedGainDb { 0.0 };
    };

    // A new kernel keeps the mix's last loudness, which only the next run of
    // playback replaces.
    explicit ReferencePlayerKernel (Shared& s) : shared (s), lastMixLufs (s.mixLufs.load (std::memory_order_relaxed)) {}

    void prepare (const kernels::ProcessSpec&);
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel

    double sampleRate = 48000.0;
    LoudnessMeter mixMeter;
    double lastMixLufs = -INFINITY;
    bool wasPlaying = false;
    float mixAmount = 1.0f;            // 1: the mix, 0: the reference
    double gainNow = 1.0;
};

} // namespace carve::plugins
