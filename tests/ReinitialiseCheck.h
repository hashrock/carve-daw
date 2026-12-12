#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace carve::test
{

// Every instrument and internal effect, rendered three times from the same
// input: by a new instance, by that instance initialised and reset again,
// and by a second new instance. All three must be the same samples. The mix
// analysis keeps one Edit and initialises and resets its plugins for every
// render, so state a plugin's reset leaves behind (a voice still sounding, a
// noise generator's position) makes the same song measure differently; and
// state shared between instances does the same to a fresh Edit.
// Prints a line per type; returns the number that failed.
// Run by carve-render --check-reinitialise.
int runReinitialiseChecks (tracktion::Engine&);

}
