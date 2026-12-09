#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#include "model/SongModel.h"

// What a generator's placements play, worked out the way the sync does it
// (sync/ClipContent.cpp, wantedNotesFor): each placement repeats its pattern
// from the placement's start and cuts it off at the placement's end. For the
// tests that change how a song is laid out -- a split, a merge, an import --
// and have to show it still plays the same notes.

namespace carve::test
{

struct Sounded
{
    double start, length;
    int pitch, velocity;
};

inline std::vector<Sounded> soundedBy (const model::Song& song, const model::Generator& generator)
{
    constexpr int maxRepeatsPlayed = 512;   // as the sync caps it
    std::vector<Sounded> out;

    for (const auto& clip : song.getPlaylist().getClips())
    {
        if (clip.getGeneratorId() != generator.getId())
            continue;

        // A clip naming no pattern plays nothing; findModelProblems is what
        // reports it.
        const auto pattern = generator.findPattern (clip.getPatternId());

        if (! pattern)
            continue;

        const auto patternLength = pattern->getLengthBeats();
        const auto clipLength = clip.getLength (patternLength);

        for (int repeat = 0; repeat < maxRepeatsPlayed && repeat * patternLength < clipLength - 1.0e-9; ++repeat)
            for (const auto& note : pattern->getNotes())
                if (const auto at = repeat * patternLength + note.getStart(); at < clipLength - 1.0e-9)
                    out.push_back ({ clip.getStart() + at, std::min (note.getLength(), clipLength - at),
                                     model::Note::clampPitch (note.getPitch() + clip.getTranspose()),
                                     note.getVelocity() });
    }

    return out;
}

// Beats in 1/64ths, which every test here keeps its notes on.
inline long long cellOf (double beat)  { return std::llround (beat * 64.0); }

using NoteCells = std::map<std::tuple<int, int, long long>, int>;

// How many notes of each pitch and velocity sound in each 1/64 of a beat.
inline NoteCells occupancy (const std::vector<Sounded>& notes)
{
    NoteCells counts;

    for (const auto& n : notes)
        for (auto c = cellOf (n.start); c < cellOf (n.start + n.length); ++c)
            ++counts[{ n.pitch, n.velocity, c }];

    return counts;
}

// How many notes of each pitch and velocity start in each 1/64 of a beat.
inline NoteCells onsets (const std::vector<Sounded>& notes)
{
    NoteCells counts;

    for (const auto& n : notes)
        ++counts[{ n.pitch, n.velocity, cellOf (n.start) }];

    return counts;
}

} // namespace carve::test
