#pragma once

#include "../fx/InstrumentFx.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::buscompressor
{

// The Acoustic Drums' bus compressor as an insert of its own: the same
// soft-knee feed-forward compressor (fx::BusCompressor), stereo-linked, with
// the dry/wet Mix that makes parallel compression one knob instead of a send.
class BusCompressor
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveBusCompressor", .name = "Bus Compressor", .shortName = "BusComp" };

    enum Parameter { threshold, ratio, attack, release, makeup, mix };
    static const std::array<ParameterInfo, 6> parameters;

    // For the window: what it has been doing (the scrolling graph) and how
    // much it is taking off now (the meter).
    struct Shared
    {
        fx::LevelHistory history;
        std::atomic<float> reductionDb { 0.0f };
    };

    static fx::BusCompressor::Settings settingsFor (std::span<const float> parameters) noexcept;

    explicit BusCompressor (Shared& s) : shared (s)  {}

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    Shared& shared;
    fx::BusCompressor compressor;
};

} // namespace carve::kernels::buscompressor
