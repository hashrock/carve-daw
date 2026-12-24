#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "model/SampleSongs.h"

namespace carve::app
{

// The songs that ship with the app, as one submenu: the demo first, then the
// sample songs. They used to be two items side by side -- "Open Demo Song" and
// "Open Sample Song" -- and nothing said how a demo differs from a sample (it
// is only the smallest of them). Each name has a few words beside it on what
// kind of song it is, since a title alone does not say which one to open.
//
// Shared by the menu bar (Main.cpp) and the logo menu (TransportBar.cpp),
// each with its own item ids: the demo's, and the first sample song's, the
// rest following in sampleSongNames() order.
namespace samplesongmenu
{
    // A few words on each of model::sampleSongNames(), by name. A song added
    // there without a line here is listed by its name alone.
    inline juce::String describe (const juce::String& name)
    {
        if (name == "Neon Streets")  return TRANS ("four-on-the-floor house, 124 BPM");
        if (name == "Boom Bap")      return TRANS ("hip-hop beat, 88 BPM");
        if (name == "Slow Bloom")    return TRANS ("ambient, no drums, 72 BPM");
        if (name == "Back Room")     return TRANS ("recorded drums and electric bass, 96 BPM");
        if (name == "Upstream")      return TRANS ("funk with vocals, 120 BPM");
        if (name == "Beyond Dusk")   return TRANS ("trap with vocals, 97 BPM");
        return {};
    }

    inline juce::String itemText (const juce::String& name, const juce::String& description)
    {
        return description.isEmpty() ? name : name + "  -  " + description;
    }

    inline juce::PopupMenu build (int demoItemId, int firstSampleItemId)
    {
        juce::PopupMenu menu;
        menu.addItem (demoItemId, itemText ("Carve Demo", TRANS ("the smallest song: bass, chords and a melody")));
        menu.addSeparator();

        const auto names = model::sampleSongNames();

        for (int i = 0; i < names.size(); ++i)
            menu.addItem (firstSampleItemId + i, itemText (names[i], describe (names[i])));

        return menu;
    }
} // namespace samplesongmenu

} // namespace carve::app
