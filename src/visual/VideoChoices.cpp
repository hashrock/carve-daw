#include "VideoChoices.h"

#include <algorithm>
#include <limits>

namespace carve::visual
{

std::vector<model::VisualPart> getPartsToShow (const model::Song& song)
{
    auto parts = model::getVisualParts (song);
    parts.erase (std::remove_if (parts.begin(), parts.end(), [] (const auto& part) { return part.notes.empty(); }), parts.end());
    return parts;
}

juce::String getUsualPartToShow (const std::vector<model::VisualPart>& parts)
{
    const auto* singer = model::findSinger (parts);
    return singer != nullptr ? singer->generatorId : juce::String();
}

double getPreviewTime (const VisualScene& scene)
{
    const model::Song song (scene.songCopy);
    auto first = std::numeric_limits<double>::max();

    const auto roll = std::find_if (scene.layers.begin(), scene.layers.end(),
                                    [] (const auto& layer) { return layer.content == model::VisualContent::pianoRoll && ! layer.hits.empty(); });
    const auto* only = roll == scene.layers.end() ? nullptr : scene.findPart (roll->hits.front().look.getSourceId());

    for (const auto& part : scene.parts)
        if (only != nullptr ? &part == only : part.heard)
            for (const auto& note : part.notes)
                first = juce::jmin (first, note.start);

    return first == std::numeric_limits<double>::max() ? 0.0 : song.secondsFromBeats (first + 0.5);
}

} // namespace carve::visual
