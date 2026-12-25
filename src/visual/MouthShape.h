#pragma once

#include <cstdint>

namespace carve::visual
{

// What a singer's mouth is seen to do: the five vowels, and shut. Fewer than
// are sung, and as many as they are drawn with (Portrait.h).
enum class MouthShape : std::uint8_t { a, i, u, e, o, closed };

constexpr int numMouthShapes = 6;

} // namespace carve::visual
