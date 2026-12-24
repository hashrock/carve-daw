// The playlist: its pattern, audio and visual clips, and an item's start,
// length and end.

#include "SongModel.h"
#include "SongTree.h"

#include <algorithm>
#include <cmath>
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

    if (const auto offset = PlaylistClip::clampOffset (placement.offset); offset > 0.0)
        clip.setProperty (ids::offset, offset, nullptr);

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

    if (file != juce::File())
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

namespace
{
    // The song's own beats and seconds carried on before its start, at the
    // tempo it starts at.
    double secondsAt (const Song& song, double beat)
    {
        return beat >= 0.0 ? song.secondsFromBeats (beat) : beat * 60.0 / song.getTempoAt (0.0);
    }

    double beatAt (const Song& song, double seconds)
    {
        return seconds >= 0.0 ? song.beatsFromSeconds (seconds) : seconds * song.getTempoAt (0.0) / 60.0;
    }
}

double PlaylistItem::getHeadSeconds (const Song& song) const
{
    switch (getKind())
    {
        case Kind::pattern:  return secondsAt (song, getStart() - PlaylistClip (state).getOffset());
        case Kind::audio:    return secondsAt (song, getStart()) - AudioClip (state).getOffsetSeconds();
        case Kind::visual:   break;
    }

    return secondsAt (song, getStart());
}

void PlaylistItem::moveHeadTo (double seconds, const Song& song, juce::UndoManager* um)
{
    if (! std::isfinite (seconds))
        return;

    switch (getKind())
    {
        case Kind::pattern:
        {
            PlaylistClip clip (state);
            const auto offsetBefore = clip.getOffset();
            const auto length = getLengthBeats (song);

            if (! length)
                return;

            const auto head = juce::jmax (beatAt (song, seconds), PlaylistClip::minLengthBeats - offsetBefore - *length);
            const auto offset = juce::jmax (0.0, -head);

            clip.setStart (juce::jmax (0.0, head), um);
            clip.setOffset (offset, um);

            if (clip.hasOwnLength())
                clip.setLength (*length + offsetBefore - offset, um);

            return;
        }

        case Kind::audio:
        {
            AudioClip clip (state);
            const auto covered = clip.getOffsetSeconds() + clip.getLengthSeconds();
            const auto head = juce::jmax (seconds, AudioClip::minLengthSeconds - covered);
            const auto offset = juce::jmax (0.0, -head);

            clip.setStart (beatAt (song, juce::jmax (0.0, head)), um);

            if (offset > 0.0 || clip.getOffsetSeconds() > 0.0)
            {
                clip.setLengthSeconds (covered - offset, um);
                clip.setOffsetSeconds (offset, um);
            }

            return;
        }

        case Kind::visual:
            setStart (beatAt (song, juce::jmax (0.0, seconds)), um);
            return;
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
