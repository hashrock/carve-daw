#pragma once

namespace carve::kernels::multiband
{

// A low, a mid and a high band: what Overtop, the Multiband Compressor and
// the Multiband Limiter split a sound into (carve-core/src/effects/crossover.rs).
inline constexpr int numBands = 3;

} // namespace carve::kernels::multiband
