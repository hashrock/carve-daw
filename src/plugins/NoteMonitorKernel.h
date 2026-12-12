#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "kernels/plugin/PluginKernel.h"

namespace carve::plugins
{

// NoteMonitorPlugin's audio side as a kernel (kernels/plugin/PluginKernel.h):
// counts note-ons and tracks held notes in Shared, which the pads read, and
// leaves the audio as it came.
class NoteMonitorKernel
{
public:
    // Whatever comes in goes out (a sampler after it clears the buffer
    // itself), so as many channels as it is given.
    static constexpr kernels::PluginInfo info { .xmlTypeName = "carveNoteMonitor", .name = "Note Monitor", .shortName = "Mon",
                                                .takesMidi = true, .maxOutputChannels = 64 };

    static const std::array<kernels::ParameterInfo, 0> parameters;

    // Read from the message thread by polling. A hit count rather than a
    // level: a drum hit is over between two timer ticks, and a counter that
    // moved says there was one where a flag would already have cleared.
    struct Shared
    {
        Shared();

        std::array<std::atomic<uint32_t>, 128> hitCounts;
        std::array<std::atomic<bool>, 128> held;

        void releaseAll() noexcept;
    };

    // A note held across a rebuild gets its note-off from the engine but not
    // through here, so a new kernel starts with nothing held.
    explicit NoteMonitorKernel (Shared& s) : shared (s)  { shared.releaseAll(); }

    void prepare (const kernels::ProcessSpec&) {}
    void process (const kernels::ProcessBlock&) noexcept;

private:
    Shared& shared;   // the Instance's, which outlives this kernel
};

} // namespace carve::plugins
