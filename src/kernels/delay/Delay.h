#pragma once

#include <vector>

#include "../plugin/EditorLayout.h"
#include "../plugin/PluginKernel.h"

namespace carve::kernels::delay
{

// A delay with the controls a delay is normally expected to have.
//
// The engine ships one, and it has three knobs: time, feedback and mix. That
// is a delay you can put on a snare and nothing else -- no ping-pong, nothing
// in the feedback path to keep the repeats from piling up, no way to lock it
// to the tempo, and no movement. This one is the same idea with the rest of
// the front panel:
//
//   - **Sync**: free, or a note division of the song's tempo. Reads the tempo
//     at the block being rendered, so it follows a tempo change mid-song.
//   - **Ping-pong**, as an amount rather than a switch. At 0 the two channels
//     are independent delays; at 1 the input is summed into the left line and
//     each side's output feeds the other, which is the bouncing repeat. In
//     between it crossfeeds, which is the useful part nobody exposes.
//   - **Offset**: the right time as a percentage of the left. Uneven bounces
//     (dotted-against-straight) come from here.
//   - **Low cut / high cut in the feedback path**, not on the output: each
//     repeat goes round the loop again, so the tail darkens the way a tape or
//     bucket-brigade one does instead of turning to mud.
//   - **An LFO on the delay time**, in quadrature between the two channels, so
//     it widens as it wobbles. Small depths are chorus; large ones with a
//     short time are the tape flutter.
//   - **Width** on the wet signal, **mix**, and an output trim.
//
// Time changes glide rather than jump: the read position is slewed, so turning
// the knob bends the pitch of what is already in the line, which is what a
// delay is expected to do and what makes the sync divisions fun to switch
// between while it plays.
class Delay
{
public:
    static constexpr PluginInfo info { .xmlTypeName = "carveDelay", .name = "Delay", .shortName = "Delay", .readsTempo = true };

    enum Parameter { sync, timeMs, offset, feedback, pingPong, lowCut, highCut, modRate, modDepth, width, mix, outputDb };
    static const std::array<ParameterInfo, 12> parameters;
    static const layout::EditorLayout editorLayout;

    // The note divisions Sync steps through, longest last. Index 0 is Free,
    // where the Time knob decides instead.
    static const char* getSyncDivisionName (int index);
    static double getSyncDivisionBeats (int index);
};

} // namespace carve::kernels::delay
