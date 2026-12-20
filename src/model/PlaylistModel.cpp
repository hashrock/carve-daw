// The playlist: its pattern, audio and visual clips, and an item's start,
// length and end.

#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <optional>
#include <vector>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// Playlist

int Playlist::getNumClips() const
{
    return countChildren (state, ids::CLIP);
}

PlaylistClip Playlist::getClip (int index) const
{
    return PlaylistClip (getChildOfType (state, ids::CLIP, index));
}

std::vector<PlaylistClip> Playlist::getClips() const
{
    return collectChildren<PlaylistClip> (state, ids::CLIP);
}

PlaylistClip Playlist::addClip (const Generator& generator, const Pattern& pattern,
                                double startBeats, juce::UndoManager* um)
{
    return addClip (generator, pattern, startBeats, {}, um);
}

PlaylistClip Playlist::addClip (const Generator& generator, const Pattern& pattern,
                                double startBeats, const ClipPlacement& placement,
                                juce::UndoManager* um)
{
    juce::ValueTree clip (ids::CLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::patternId, pattern.getId(), nullptr);
    clip.setProperty (ids::start, PlaylistClip::clampStart (startBeats), nullptr);

    // Through the setters' clamps, and only when the placement has something
    // to say: an absent length and a zero transpose are what a plain clip
    // has, so writing them out unconditionally would put properties into
    // every song that never had them.
    if (placement.length)
        clip.setProperty (ids::length, PlaylistClip::clampLength (*placement.length), nullptr);

    if (placement.transpose != 0)
        clip.setProperty (ids::transpose, PlaylistClip::clampTranspose (placement.transpose), nullptr);

    // The tree is complete before it is attached, so everything listening to
    // the playlist sees the finished placement on its first callback.
    state.appendChild (clip, um);
    return PlaylistClip (clip);
}

void Playlist::removeClip (const PlaylistClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<AudioClip> Playlist::getAudioClips() const
{
    return collectChildren<AudioClip> (state, ids::AUDIOCLIP);
}

AudioClip Playlist::addAudioClip (const Generator& generator, const juce::File& file,
                                  double startBeats, double lengthSeconds, juce::UndoManager* um)
{
    juce::ValueTree clip (ids::AUDIOCLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::start, std::max (0.0, startBeats), nullptr);
    clip.setProperty (ids::length, std::max (AudioClip::minLengthSeconds, lengthSeconds), nullptr);
    state.appendChild (clip, um);

    AudioClip wrapper (clip);
    wrapper.setFile (file, um);
    return wrapper;
}

void Playlist::removeAudioClip (const AudioClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<VisualClip> Playlist::getVisualClips() const
{
    return collectChildren<VisualClip> (state, ids::VISUALCLIP);
}

VisualClip Playlist::addVisualClip (const Generator& generator, const juce::File& file, double startBeats,
                                    double lengthBeats, juce::UndoManager* um)
{
    juce::ValueTree clip (ids::VISUALCLIP);
    clip.setProperty (ids::id, newId(), nullptr);
    clip.setProperty (ids::generatorId, generator.getId(), nullptr);
    clip.setProperty (ids::start, VisualClip::clampStart (startBeats), nullptr);
    clip.setProperty (ids::length, VisualClip::clampLength (lengthBeats), nullptr);
    FileRef::setFile (clip, file, nullptr);
    state.appendChild (clip, um);
    return VisualClip (clip);
}

void Playlist::removeVisualClip (const VisualClip& clip, juce::UndoManager* um)
{
    state.removeChild (clip.state, um);
}

std::vector<PlaylistItem> Playlist::getItems() const
{
    std::vector<PlaylistItem> items;

    for (const auto& child : state)
        if (PlaylistItem::isPlacement (child))
            items.emplace_back (child);

    return items;
}

void Playlist::removeItem (const PlaylistItem& item, juce::UndoManager* um)
{
    state.removeChild (item.state, um);
}

//==============================================================================
// PlaylistItem

void PlaylistItem::setStart (double beats, juce::UndoManager* um)
{
    switch (getKind())
    {
        case Kind::pattern:  PlaylistClip (state).setStart (beats, um); return;
        case Kind::audio:    AudioClip (state).setStart (beats, um); return;
        case Kind::visual:   VisualClip (state).setStart (beats, um); return;
    }
}

std::optional<double> PlaylistItem::getLengthBeats (const Song& song) const
{
    switch (getKind())
    {
        case Kind::pattern:
        {
            const PlaylistClip clip (state);

            if (auto generator = song.findGenerator (clip.getGeneratorId()))
                if (auto pattern = generator->findPattern (clip.getPatternId()))
                    return clip.getLength (pattern->getLengthBeats());

            return std::nullopt;
        }

        case Kind::audio:
        {
            const AudioClip clip (state);
            return song.beatsFromSeconds (song.secondsFromBeats (clip.getStart()) + clip.getLengthSeconds())
                     - clip.getStart();
        }

        case Kind::visual:
            return VisualClip (state).getLength();
    }

    return std::nullopt;
}

std::optional<double> PlaylistItem::getEndBeats (const Song& song) const
{
    // The audio end straight from the tempo walk rather than start + length,
    // which would round twice.
    if (getKind() == Kind::audio)
    {
        const AudioClip clip (state);
        return song.beatsFromSeconds (song.secondsFromBeats (clip.getStart()) + clip.getLengthSeconds());
    }

    if (const auto length = getLengthBeats (song))
        return getStart() + *length;

    return std::nullopt;
}

} // namespace carve::model
