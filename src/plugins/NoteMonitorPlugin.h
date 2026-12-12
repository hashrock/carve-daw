#pragma once

#include <cstdint>

#include "KernelPlugin.h"
#include "NoteMonitorKernel.h"

namespace carve::plugins
{

// Watches the MIDI on its way into an instrument and keeps, per note, whether
// the note is held and how many times it has been struck. Nothing else: the
// audio goes through untouched and no state is saved.
//
// It exists so a drum kit's pads can light while they sound. The engine
// offers no other view of that: the sampler keeps its voices private, and
// the MIDI a track plays is assembled on the audio thread from clips and
// guide notes, so the only place both kinds of hit can be seen is in the
// plugin chain, just before the sampler. EditSync puts one of these there on
// every drum kit's track (see ensureNoteMonitor) and leaves it alone across
// resyncs, the way it leaves the aux sends -- it carries no effect id and is
// not an instrument type, so the chain sync passes it by.
//
// The counting is NoteMonitorKernel's, on Carve's plugin type.
class NoteMonitorPlugin : public KernelPlugin<NoteMonitorKernel>
{
public:
    explicit NoteMonitorPlugin (te::PluginCreationInfo info) : KernelPlugin (info) {}

    // Never something to put in a clip or a rack: it is EditSync's, and
    // means nothing anywhere but in front of a kit.
    bool canBeAddedToClip() override    { return false; }
    bool canBeAddedToRack() override    { return false; }
    bool canBeAddedToMaster() override  { return false; }

    struct NoteActivity
    {
        uint32_t hits = 0;    // note-ons seen so far; wraps, compare for change only
        bool held = false;    // a note-on with no note-off yet
    };

    // Safe from any thread; nothing is locked.
    NoteActivity getActivity (int midiNote) const
    {
        if (midiNote < 0 || midiNote >= 128)
            return {};

        const auto& s = getShared();
        return { s.hitCounts[(size_t) midiNote].load (std::memory_order_relaxed),
                 s.held[(size_t) midiNote].load (std::memory_order_relaxed) };
    }
};

} // namespace carve::plugins
