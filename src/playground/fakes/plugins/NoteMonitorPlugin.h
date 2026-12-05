#pragma once

// NOT the plugin. The UI playground's stand-in for src/plugins/NoteMonitorPlugin.h
// (a te::Plugin): the one call DrumPadGrid makes of it, answered from counts a
// story sets, so a pad can be shown lit. Only carve-playground finds this file;
// see fakes/tracktion_engine/tracktion_engine.h.

#include <array>
#include <cstdint>

#include <tracktion_engine/tracktion_engine.h>   // the fake: te::SafeSelectable, which DrumPadGrid.h holds this in

namespace carve::plugins
{

class NoteMonitorPlugin
{
public:
    struct NoteActivity
    {
        uint32_t hits = 0;
        bool held = false;
    };

    NoteActivity getActivity (int midiNote) const
    {
        return midiNote >= 0 && midiNote < 128 ? notes[(size_t) midiNote] : NoteActivity();
    }

    // A note-on (and, unless held, its note-off) since the grid last looked.
    void hit (int midiNote, bool held = false)
    {
        if (midiNote >= 0 && midiNote < 128)
        {
            ++notes[(size_t) midiNote].hits;
            notes[(size_t) midiNote].held = held;
        }
    }

private:
    std::array<NoteActivity, 128> notes {};
};

} // namespace carve::plugins
