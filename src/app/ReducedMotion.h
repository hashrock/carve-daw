#pragma once

namespace carve::app
{

// Whether the system is set to show less movement (macOS and iOS "Reduce
// motion", Windows "Animation effects" off, Android "Remove animations"). Asked each time: it can change
// while the app runs. Elsewhere there is no one setting to ask, and it is
// false.
bool isMotionReduced();

} // namespace carve::app
