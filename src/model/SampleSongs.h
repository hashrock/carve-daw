#pragma once

#include "SongModel.h"

namespace carve::model
{

// The songs the app ships with, past the one-screen demo: whole little
// arrangements to open, take apart and play with. Most are built in code; the
// ones with vocals were made in the app, and their .carve files (assets/songs)
// are compiled in. All of them use the internal instruments only, so that none
// can arrive with a missing file or a path from somebody else's machine.
//
// Names as the menu shows them, in the order it shows them.
juce::StringArray sampleSongNames();

// One of the above, freshly built. An index outside the list gives the demo
// song, so a caller that has been handed a stale menu index still opens
// something rather than nothing.
Song buildSampleSong (int index);

} // namespace carve::model
