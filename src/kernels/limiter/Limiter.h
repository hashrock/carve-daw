#pragma once

#include <array>
#include <atomic>
#include <span>
#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::limiter
{

// A brickwall limiter, and the reason every new song has one on its master.
//
// Summing a handful of generators past 0dBFS is the easiest mistake to make in
// a DAW and the least obvious one to hear: the render clips, and what you get
// back is a crackle you then go hunting for in the parts. This sits at the end
// of the master chain and makes that impossible without taking anything away
// from a mix that was never near the ceiling.
//
// It looks ahead. The signal is delayed by a couple of milliseconds while the
// gain is worked out from what is *about* to arrive, so the reduction is
// already in place when the peak gets there -- which is the difference between
// a limiter and a compressor with a fast attack, and the difference between
// catching a transient and squashing everything around it. The gain is the
// running minimum over that window (a monotonic deque, so it costs a push and
// a pop per sample however long the window is), smoothed on the way down and
// released slowly on the way up, with a hard clip at the ceiling behind it all
// as the guarantee.
//
// Stereo-linked: both channels take the same gain, or a loud left would pull
// the image over every time it peaked.
//
// The latency it adds is reported, so the engine lines the rest of the mix up
// with it rather than letting the master drift a couple of milliseconds late.
class Limiter
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveLimiter", .name = "Limiter", .shortName = "Limit" };

    enum Parameter { inputDb, ceilingDb, releaseMs };
    static const std::array<ParameterInfo, 3> parameters;
    static const layout::EditorLayout editorLayout;

    // For the window's reduction meter: positive dB, 0 when doing nothing.
    // Written once a block on the audio thread, read on the message thread.
    struct Shared
    {
        std::atomic<float> gainReductionDb { 0.0f };
    };

    // For the port (kernels/plugin/RustPort.h): the reduction it reports, as
    // carve-core/src/effects/limiter.rs numbers it, into the meter.
    static void publishMeters (Shared& s, std::span<const float> meters) noexcept
    {
        if (! meters.empty())
            s.gainReductionDb.store (meters[0], std::memory_order_relaxed);
    }

    // A new kernel starts the meter at zero.
    struct PortBridge
    {
        static constexpr size_t numInputs = 0;

        explicit PortBridge (Shared& s)  { s.gainReductionDb.store (0.0f, std::memory_order_relaxed); }

        void prepare (const ProcessSpec&) {}
        void before (const ProcessBlock&, std::span<float>, std::span<const double>&) noexcept {}
        void after (const ProcessBlock&) noexcept {}
    };

    // It delays what passes through, by what the port says (RustPort).
    static constexpr bool reportsLatency = true;
};

} // namespace carve::kernels::limiter
