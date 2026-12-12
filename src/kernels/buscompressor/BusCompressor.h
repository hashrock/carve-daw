#pragma once

#include <array>
#include <span>

#include "../fx/InstrumentFx.h"
#include "../plugin/EditorLayout.h"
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
    static const layout::EditorLayout editorLayout;

    // For the window: what it has been doing (the scrolling graph) and how
    // much it is taking off now (the meter).
    struct Shared
    {
        fx::LevelHistory history;
        std::atomic<float> reductionDb { 0.0f };
    };

    static fx::BusCompressor::Settings settingsFor (std::span<const float> parameters) noexcept;

    explicit BusCompressor (Shared& s) : shared (s)  {}

    // For the port (kernels/plugin/RustPort.h): the reduction and the input
    // peak it reports, as carve-core/src/effects/bus_compressor.rs numbers
    // them, into the meter and the window's history as process() keeps them
    // (none after a block with no audio, which process() leaves out). And
    // read back for --check-rust-ports: the meter and the history's head.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (meters.size() < 2)
            return;

        s.history.push (juce::Decibels::gainToDecibels (meters[1], -100.0f), meters[0]);
        s.reductionDb.store (meters[0], std::memory_order_relaxed);
    }

    static std::array<float, 4> meterValues (const Shared& s) noexcept
    {
        const auto latest = s.history.get (0);
        return { s.reductionDb.load (std::memory_order_relaxed), latest.inputDb, latest.reductionDb,
                 (float) s.history.getWriteIndex() };
    }

    void prepare (const ProcessSpec&);
    void process (const ProcessBlock&) noexcept;

private:
    Shared& shared;
    fx::BusCompressor compressor;
};

} // namespace carve::kernels::buscompressor
