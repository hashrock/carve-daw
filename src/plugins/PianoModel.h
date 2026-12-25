#pragma once

namespace carve::plugins::piano
{

// The Modelled Piano's keyboard, for the editor to draw. The model itself is
// carve-core's (carve-core/src/instruments/piano.rs).
constexpr int lowestKey = 21, highestKey = 108;   // A0 .. C8

} // namespace carve::plugins::piano
