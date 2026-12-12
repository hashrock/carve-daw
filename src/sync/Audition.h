#pragma once

#include <algorithm>
#include <vector>

#include "model/SongModel.h"

namespace carve::sync
{

// Pattern mode: instead of the playlist, one pattern per generator -- the one
// its window last showed -- each placed at beat zero on its own track, so the
// user hears the patterns being worked on together and nothing else, Orion's
// Pattern/Song switch. The transport loops over the longest of them and the
// shorter ones repeat to fill that, so a one-bar hat pattern keeps going under
// a four-bar bass line the way it would on the playlist. A generator with no
// entry here plays nothing.
struct Audition
{
    struct Entry
    {
        juce::String generatorId, patternId;
        bool operator== (const Entry&) const = default;
    };

    // At most one entry per generator; the sync only ever looks a generator's
    // own entry up, so order is immaterial but kept in generator order by the
    // caller for stable value comparison.
    std::vector<Entry> entries;

    bool operator== (const Audition&) const = default;

    const Entry* findEntry (const juce::String& generatorId) const
    {
        for (const auto& entry : entries)
            if (entry.generatorId == generatorId)
                return &entry;

        return nullptr;
    }
};

// The loop Pattern mode runs: the longest auditioned pattern's length, which
// the others repeat to fill. Zero when no entry names a pattern with any
// length. One definition, so the clips the sync builds and the loop range
// the transport bar sets can never disagree about it.
inline double auditionLengthBeats (const model::Song& song, const Audition& audition)
{
    double longest = 0.0;
    for (const auto& entry : audition.entries)
        if (auto generator = song.findGenerator (entry.generatorId))
            if (auto pattern = generator->findPattern (entry.patternId))
                longest = std::max (longest, pattern->getLengthBeats());
    return longest;
}

} // namespace carve::sync
