#pragma once

namespace carve::test
{

// Every instrument and internal effect as carve-core plays it (CorePlugin,
// with a Shared of its own, as an export or the mix analysis makes it),
// rendered three times from the same input: by a new instance, by that
// instance prepared again, and by a second new instance. All three must be
// the same samples: the mix analysis renders the same song again and again,
// so state a kernel leaves behind (a voice still sounding, a noise
// generator's position) or shares between instances makes the same song
// measure differently. Prints a line per type; returns the number that
// failed. Run by carve-render --check-reinitialise.
int runReinitialiseChecks();

}
