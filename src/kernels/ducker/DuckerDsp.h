#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <vector>

// The Ducker's arithmetic, with nothing of the engine in it, so that the
// tests and the effect window's drawing use the very functions the plugin
// runs (see Ducker.h beside it, and plugins/DuckerPlugin.h).
//
// A ducker here is not a sidechain compressor. It never listens to the kick:
// it is handed the times the kick's notes start, and at every sample it works
// out how long ago the last one was and reads a fixed shape at that age.
// Everything follows from that being a function of the song position alone --
//
//   * it is the same on every pass: a loop, a jump, a render from the middle,
//     an offline export at any speed all read the same gain at the same beat,
//     because there is no envelope state to have drifted
//   * it starts on the note, not a few milliseconds after the kick has
//     become loud enough to cross a threshold
//   * the kick's own sound (a long tail, a quiet patch, a muted track) has
//     no say in how deep or how long the pump is
//
// -- which is why it can only be triggered by something whose notes *are* its
// hits: the Kick Designer.
namespace carve::kernels::ducker
{

// The settings, in the units the plugin's parameters show.
struct Settings
{
    double depth = 0.8;        // 0..1: how far the gain goes down (1 = to silence)
    double attackMs = 3.0;     // from the note to the bottom
    double holdMs = 0.0;       // at the bottom
    double releaseMs = 200.0;  // back up to unity, when not synced
    int sync = 0;              // 0 = off, else an index into releaseDivisions
    double curve = 0.0;        // -1..1: how the release comes back (see recovery)
};

// The release lengths a synced ducker offers, in beats, and what they are
// called. Index 0 is "off": the release is the millisecond value.
struct Division
{
    const char* name;
    double beats;
};

inline constexpr Division releaseDivisions[] =
{
    { "Off",  0.0 },
    { "1/32", 0.125 },
    { "1/16", 0.25 },
    { "1/8",  0.5 },
    { "1/8.", 0.75 },
    { "1/4",  1.0 },
    { "1/4.", 1.5 },
    { "1/2",  2.0 },
};

inline constexpr int numReleaseDivisions = (int) (sizeof (releaseDivisions) / sizeof (releaseDivisions[0]));

// One kick note: when it starts, in seconds of edit time, and how long a beat
// is there -- carried per note so that a synced release follows a tempo
// change instead of using whatever tempo the song started at.
struct Trigger
{
    double time = 0.0;
    double secondsPerBeat = 0.5;

    // Exact on purpose: the sync compares a freshly read list with the one
    // the plugin has, to hand over nothing when nothing moved.
    bool operator== (const Trigger& other) const
    {
        const std::equal_to<double> same;
        return same (time, other.time) && same (secondsPerBeat, other.secondsPerBeat);
    }
};

inline int clampSync (int sync)
{
    return std::clamp (sync, 0, numReleaseDivisions - 1);
}

inline double releaseSeconds (const Settings& s, double secondsPerBeat)
{
    const auto sync = clampSync (s.sync);

    if (sync > 0)
        return releaseDivisions[sync].beats * secondsPerBeat;

    return std::max (0.0, s.releaseMs) * 0.001;
}

// How far along the release the gain has come back, for x from 0 (still at
// the bottom) to 1 (back at unity). Curve 0 is a straight line; towards +1 it
// stays down longer and swells back late (the classic pump); towards -1 it
// springs most of the way back at once and creeps the rest.
inline double recovery (double x, double curve)
{
    x = std::clamp (x, 0.0, 1.0);
    const auto exponent = std::pow (4.0, std::clamp (curve, -1.0, 1.0));
    return std::pow (x, exponent);
}

// How much one note is pulling the level down, age seconds after it: 0 not
// at all, 1 the full depth. Before the note (negative age) it is 0.
inline double duckAmount (const Settings& s, double age, double secondsPerBeat)
{
    if (age < 0.0)
        return 0.0;

    const auto attack = std::max (0.0, s.attackMs) * 0.001;

    if (age < attack)
        return age / attack;

    age -= attack;
    const auto hold = std::max (0.0, s.holdMs) * 0.001;

    if (age < hold)
        return 1.0;

    age -= hold;
    const auto release = releaseSeconds (s, secondsPerBeat);

    if (release <= 0.0 || age >= release)
        return 0.0;

    return 1.0 - recovery (age / release, s.curve);
}

// The gain for one note on its own, as the window draws it.
inline double gainAfterTrigger (const Settings& s, double age, double secondsPerBeat)
{
    return 1.0 - std::clamp (s.depth, 0.0, 1.0) * duckAmount (s, age, secondsPerBeat);
}

// The index of the last trigger at or before t, or -1. Triggers are sorted.
inline int lastTriggerAtOrBefore (const std::vector<Trigger>& triggers, double t)
{
    const auto after = std::upper_bound (triggers.begin(), triggers.end(), t,
                                         [] (double time, const Trigger& trigger) { return time < trigger.time; });
    return (int) (after - triggers.begin()) - 1;
}

// The gain at a point in the song. The two most recent notes are both
// consulted, and the deeper of the two wins: a note that arrives while the
// last one is still coming back starts its attack from where that one has got
// to, rather than jumping up to unity first.
inline double gainAt (const Settings& s, const std::vector<Trigger>& triggers, double t, int index)
{
    double amount = 0.0;

    for (int i = index; i >= 0 && i >= index - 1; --i)
    {
        const auto& trigger = triggers[(size_t) i];
        amount = std::max (amount, duckAmount (s, t - trigger.time, trigger.secondsPerBeat));
    }

    return 1.0 - std::clamp (s.depth, 0.0, 1.0) * amount;
}

inline double gainAt (const Settings& s, const std::vector<Trigger>& triggers, double t)
{
    return gainAt (s, triggers, t, lastTriggerAtOrBefore (triggers, t));
}

// The per-sample side, kept across blocks. Only the smoothing lives here: a
// one-pole of half a millisecond that takes the edge off the two steps the
// shape can have -- the transport starting or stopping (the gain goes to or
// from unity), and an attack set near zero.
struct Processor
{
    double sampleRate = 44100.0;
    double current = 1.0;

    void reset (double rate)
    {
        sampleRate = rate > 0.0 ? rate : 44100.0;
        current = 1.0;
    }

    double smoothingCoefficient() const
    {
        return 1.0 - std::exp (-1.0 / (0.0005 * sampleRate));
    }

    // Applies the ducking to numSamples samples starting at blockStart
    // seconds of edit time. Not playing (or no triggers) heads for unity.
    // Returns the last gain, for a meter.
    double process (const Settings& s, const std::vector<Trigger>* triggers, bool playing,
                    double blockStart, float* const* channels, int numChannels, int numSamples)
    {
        const auto coefficient = smoothingCoefficient();
        const bool active = playing && triggers != nullptr && ! triggers->empty() && s.depth > 0.0;
        int index = active ? lastTriggerAtOrBefore (*triggers, blockStart) : -1;

        for (int i = 0; i < numSamples; ++i)
        {
            double target = 1.0;

            if (active)
            {
                const auto t = blockStart + (double) i / sampleRate;

                while (index + 1 < (int) triggers->size() && (*triggers)[(size_t) index + 1].time <= t)
                    ++index;

                target = gainAt (s, *triggers, t, index);
            }

            current += (target - current) * coefficient;

            for (int c = 0; c < numChannels; ++c)
                channels[c][i] *= (float) current;
        }

        return current;
    }
};

} // namespace carve::kernels::ducker
