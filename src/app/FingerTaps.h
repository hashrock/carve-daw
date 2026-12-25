#pragma once

#include <algorithm>
#include <cstdint>
#include <map>

// A tap of two or three fingers at once: the undo and redo a drawing app on a
// tablet has, there being no keyboard.
//
// Each finger is told here as it comes down, moves and goes up, and the last
// one up says whether the whole of it was a tap: the fingers on the glass
// together, briefly, and barely moved. Free of JUCE, like NoteGestures.h, so
// the test target can reach it; see tests/FingerTapTests.cpp.

namespace carve::app::gestures
{

class FingerTaps
{
public:
    // From the first finger down to the last one up: longer is a hold, or
    // the start of a pinch that thought better of it.
    static constexpr std::int64_t maxMilliseconds = 300;

    // How far any finger may wander, in screen points, and still be tapping:
    // a finger is never quite still, a pinch or a stroke moves further.
    static constexpr float maxMovement = 12.0f;

    void fingerDown (int finger, std::int64_t milliseconds, float x, float y)
    {
        if (fingers.empty())
        {
            startTime = milliseconds;
            mostAtOnce = 0;
            moved = false;
        }

        fingers[finger] = { x, y };
        mostAtOnce = std::max (mostAtOnce, (int) fingers.size());
    }

    void fingerMoved (int finger, float x, float y)
    {
        const auto found = fingers.find (finger);

        if (found == fingers.end())
            return;

        const auto dx = x - found->second.x, dy = y - found->second.y;

        if (dx * dx + dy * dy > maxMovement * maxMovement)
            moved = true;
    }

    // How many fingers tapped, once the last of them is up: two or more, or
    // none -- not a tap, or not over yet. One finger is never a tap here: it
    // is drawing.
    int fingerUp (int finger, std::int64_t milliseconds)
    {
        if (fingers.erase (finger) == 0 || ! fingers.empty())
            return 0;

        if (mostAtOnce < 2 || moved || milliseconds - startTime > maxMilliseconds)
            return 0;

        return mostAtOnce;
    }

    // Whatever the fingers there do now, it is no tap.
    void callOff()  { moved = true; }

    bool isEmpty() const  { return fingers.empty(); }

private:
    struct Point { float x = 0.0f, y = 0.0f; };

    // Where each finger came down: it is measured from there.
    std::map<int, Point> fingers;
    std::int64_t startTime = 0;
    int mostAtOnce = 0;
    bool moved = false;
};

} // namespace carve::app::gestures
