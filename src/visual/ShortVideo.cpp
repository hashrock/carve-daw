#include "ShortVideo.h"

#include <algorithm>
#include <limits>

namespace carve::visual
{

VisualScene buildShortVideo (const model::Song& liveSong, const ShortVideo& video)
{
    model::Song song (liveSong.state.createCopy());

    for (const auto& generator : song.getGenerators())
        if (generator.isVisual())
            song.removeGenerator (generator, nullptr);

    song.setVideoShape (model::Song::VideoShape::portrait, nullptr);

    const auto row = song.addGenerator ("Short", model::Generator::visualPianoRollType, nullptr);

    // Past the end as well, for the tail's last frames.
    const auto clip = song.getPlaylist().addVisualClip (row, {}, 0.0, song.getLengthBeats() + 64.0, nullptr);
    model::VisualLook (clip.state).setSourceId (video.sourceId, nullptr);

    auto scene = VisualScene::build (song, nullptr);
    scene.backdrop = juce::Image (juce::Image::RGB, scene.size.width, scene.size.height, true);

    // Cut and scaled once, here, rather than again for each frame.
    juce::Graphics g (scene.backdrop);
    g.fillAll (juce::Colour (0xff20202a));

    if (video.picture.isValid())
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (video.picture, scene.backdrop.getBounds().toFloat(),
                     juce::RectanglePlacement (juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination));
    }

    return scene;
}

std::vector<model::VisualPart> getShortVideoParts (const model::Song& song)
{
    auto parts = model::getVisualParts (song);
    parts.erase (std::remove_if (parts.begin(), parts.end(), [] (const auto& part) { return part.notes.empty(); }), parts.end());
    return parts;
}

juce::String getDefaultShortVideoSource (const std::vector<model::VisualPart>& parts)
{
    for (const auto& part : parts)
        if (part.heard && ! part.lines.empty())
            return part.generatorId;

    return {};
}

double getShortVideoPreviewTime (const VisualScene& scene, double startSeconds)
{
    const model::Song song (scene.songCopy);
    const auto startBeat = song.beatsFromSeconds (startSeconds);
    auto first = std::numeric_limits<double>::max();

    const auto* only = scene.layers.empty() || scene.layers.front().hits.empty()
                           ? nullptr : scene.findPart (scene.layers.front().hits.front().look.getSourceId());

    for (const auto& part : scene.parts)
        if (only != nullptr ? &part == only : part.heard)
            for (const auto& note : part.notes)
                if (note.start >= startBeat)
                    first = juce::jmin (first, note.start);

    return first == std::numeric_limits<double>::max() ? startSeconds : song.secondsFromBeats (first + 0.5);
}

} // namespace carve::visual
