#pragma once

#include <carve_singing.h>
#include <juce_core/juce_core.h>

// A UTAU singer's dynamics (model::Pattern::Controller::singDynamics) as the
// MIDI CC 11 it goes out as, and back. Two places need the same scale -- the
// sync, which writes the curve into the clip, and the singer
// (plugins::UtauPlugin), which reads it -- so it is here, below both of them,
// rather than in the song model only the sync includes.
namespace carve::voice::sungDynamics
{

// The range, in dB from what the notes' velocities say.
inline constexpr float minDb = -24.0f, maxDb = 12.0f;

// 0 dB is step 96, so the resting value goes out and comes back exactly: a
// quarter dB a step below it, and the 12 dB above spread over the 31 steps
// left.
inline constexpr int restStep = 96;

inline int toStep (float db)
{
    db = juce::jlimit (minDb, maxDb, db);
    const auto step = db <= 0.0f ? restStep * (1.0f - db / minDb)
                                 : restStep + (127 - restStep) * db / maxDb;
    return juce::jlimit (0, 127, juce::roundToInt (step));
}

// carve-core's own (carve-core/src/instruments/utau.rs), which the singer plays by.
inline float fromStep (int step)
{
    return carve_sung_dynamics_db (step);
}

} // namespace carve::voice::sungDynamics
