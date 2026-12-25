#pragma once

#include <algorithm>
#include <vector>

#include <juce_core/juce_core.h>

#include "model/GeneratorTypes.h"
#include "model/SongModel.h"

namespace carve::app
{

// A singer with no voicebank plays nothing, and its clips look like any other's.
inline bool lacksVoice (const model::Generator& generator)
{
    return generator.getTypeInfo().readsSingParams && generator.getSounds().empty();
}

// The singers an export would be missing for want of a voicebank: what they
// have on the playlist, between these beats, has notes to sing. One that is
// muted, or left out by another's solo, is not missed.
inline std::vector<model::Generator> singersMissingFrom (const model::Song& song, juce::Range<double> beats)
{
    const auto generators = song.getGenerators();
    const auto either = [&song] (const model::Generator& g, auto isSet)
    {
        const auto group = song.findGroup (g.getGroupId());
        return isSet (g) || (group && isSet (*group));
    };
    const auto muted = [&either] (const model::Generator& g) { return either (g, [] (const auto& x) { return x.isMuted(); }); };
    const auto soloed = [&either] (const model::Generator& g) { return either (g, [] (const auto& x) { return x.isSoloed(); }); };
    const bool anySolo = std::any_of (generators.begin(), generators.end(),
                                      [&soloed] (const model::Generator& g) { return ! g.isVisual() && soloed (g); });

    std::vector<model::Generator> missing;

    for (const auto& generator : generators)
    {
        if (! lacksVoice (generator) || muted (generator) || (anySolo && ! soloed (generator)))
            continue;

        const auto clips = song.getPlaylist().getClips();
        const bool sings = std::any_of (clips.begin(), clips.end(), [&generator, &beats] (const model::PlaylistClip& clip)
        {
            const auto pattern = clip.getGeneratorId() == generator.getId() ? generator.findPattern (clip.getPatternId()) : std::nullopt;
            return pattern && pattern->getNumNotes() > 0
                   && beats.intersects ({ clip.getStart(), clip.getStart() + clip.getPlayedLength (pattern->getLengthBeats()) });
        });

        if (sings)
            missing.push_back (generator);
    }

    return missing;
}

} // namespace carve::app
