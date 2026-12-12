#include "NoteMonitorKernel.h"

namespace carve::plugins
{

const std::array<kernels::ParameterInfo, 0> NoteMonitorKernel::parameters {};

NoteMonitorKernel::Shared::Shared()
{
    for (auto& count : hitCounts)
        count.store (0, std::memory_order_relaxed);

    releaseAll();
}

void NoteMonitorKernel::Shared::releaseAll() noexcept
{
    for (auto& h : held)
        h.store (false, std::memory_order_relaxed);
}

void NoteMonitorKernel::process (const kernels::ProcessBlock& block) noexcept
{
    // What a playhead jump or a mute turns into: the sampler treats it as an
    // all-notes-off, so the pads do too.
    if (block.allNotesOff)
        shared.releaseAll();

    for (const auto& m : block.midi)
    {
        if (m.isNoteOn())
        {
            const auto note = (size_t) m.getNoteNumber();
            shared.hitCounts[note].fetch_add (1, std::memory_order_relaxed);
            shared.held[note].store (true, std::memory_order_relaxed);
        }
        else if (m.isNoteOff())
        {
            shared.held[(size_t) m.getNoteNumber()].store (false, std::memory_order_relaxed);
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            shared.releaseAll();
        }
    }
}

} // namespace carve::plugins
