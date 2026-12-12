#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// carve-core playing songs on the audio device in tracktion's place
// (sync::CorePlayback, the app's CARVE_CORE_PLAYBACK), driven block by block
// through the engine's hosted device with EditSync running as in the app.
// Per song: that it plays the same samples as tracktion playing the song on
// the same device; that handing it the same song again while it plays
// changes no sample; that a fader moved while it plays is heard from the
// reload on and not before; that a loop keeps the playhead inside it; and
// that tracktion's playback graph stays away throughout. `song`: a .carve
// file, or none for the sample songs. Returns the number of failed checks.
// Only in a build with carve-core. Run by carve-render --check-core-playback.
int runCorePlaybackCheck (tracktion::Engine&, const juce::File& song);

}
