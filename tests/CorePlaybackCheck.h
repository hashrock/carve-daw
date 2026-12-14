#pragma once

#include <juce_core/juce_core.h>

namespace carve::test
{

// carve-core playing songs on the audio device (sync::CorePlayback, as the
// app plays them), driven block by block through a device of the check's own
// with the song edited as in the app. Per song: that it plays as tracktion
// did, as kept (CoreReferences.h), and as its export; that handing it the
// same song again while it plays changes no sample; that a fader moved
// while it plays is heard from the reload on and not before; that a loop
// keeps the playhead inside it. `song`: a .carve file, or none for the
// sample songs and a song with a Ducker (its window's readings arrive, and a
// kick note added while it plays is followed). Returns the number of failed checks. Run by carve-render
// --check-core-playback.
int runCorePlaybackCheck (const juce::File& song);

// The same playback, with the note, clip or pattern that sounds deleted:
// the note must end. Prints a report; returns the number of scenarios that
// failed. Run by carve-render --check-note-offs (spec/notes.qnt's
// `playback` is the model of it).
int runNoteOffPlaybackChecks();

}
