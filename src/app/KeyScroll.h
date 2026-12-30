#pragma once

#include <algorithm>
#include <cstdint>

namespace carve::app
{

// How the scroll keys move a view: how much of it a press goes, and whether
// presses that follow each other quickly go further. A dial that sends keys is
// what the second is for: turned slowly it steps, spun it covers ground.
struct KeyScrolling
{
    // A press goes one part in this many of the view.
    enum class Step { sixteenth = 16, eighth = 8, quarter = 4, half = 2, whole = 1 };

    // The most a press is multiplied by.
    enum class Acceleration { none = 1, gentle = 2, strong = 4 };

    Step step = Step::quarter;
    Acceleration acceleration = Acceleration::none;

    bool operator== (const KeyScrolling&) const = default;
};

// One view's run of presses. Plain numbers, with the time given, so it is
// tested without a component or a clock.
class KeyScroll
{
public:
    // How far a press goes, in pixels: `wayX` and `wayY` are -1, 0 or 1, and
    // `extent` the view's size along the way.
    int press (const KeyScrolling& settings, int wayX, int wayY, int extent, std::uint32_t nowMs)
    {
        // Unsigned, so the counter may wrap between two presses.
        const auto gap = (std::uint32_t) (nowMs - lastMs);
        const bool same = pressed && wayX == lastX && wayY == lastY && gap < slowestMs;
        const auto most = (double) (int) settings.acceleration;

        if (same)
        {
            // Halfway to what this speed asks for: two clicks a dial happens
            // to send together are not a spin.
            const auto speed = std::clamp ((double) (slowestMs - gap) / (double) (slowestMs - fastestMs), 0.0, 1.0);
            factor = (std::min (factor, most) + 1.0 + (most - 1.0) * speed) / 2.0;
        }
        else
        {
            factor = 1.0;
        }

        pressed = true;
        lastX = wayX;
        lastY = wayY;
        lastMs = nowMs;
        return std::max (1, (int) (factor * (double) extent / (double) (int) settings.step + 0.5));
    }

    // Presses further apart than the first are single ones; as close as the
    // second, about a held key's repeat, they go as far as they can.
    static constexpr std::uint32_t slowestMs = 160, fastestMs = 35;

private:
    bool pressed = false;
    int lastX = 0, lastY = 0;
    std::uint32_t lastMs = 0;
    double factor = 1.0;
};

} // namespace carve::app
