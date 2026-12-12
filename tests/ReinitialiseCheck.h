#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// Every instrument and internal effect, rendered four times from the same
// input: by a new instance, by that instance initialised and reset again, by
// a second new instance, and by the first after playing once and then only
// reset() while it stays initialised. All four must be the same samples. The mix
// analysis keeps one Edit and initialises and resets its plugins for every
// render, so state a plugin's reset leaves behind (a voice still sounding, a
// noise generator's position) makes the same song measure differently; and
// state shared between instances does the same to a fresh Edit.
// The last is what the analysis does when playback already holds the plugin;
// a few types fail it today and are listed as known until they move onto
// Carve's own plugin type (kernels/plugin/PluginKernel.h).
// Prints a line per type; returns the number that failed.
// Run by carve-render --check-reinitialise.
int runReinitialiseChecks (tracktion::Engine&);

}
