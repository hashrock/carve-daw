// Files dragged onto the grid from the Finder or the sample browser: which
// row and beat a drop would land on, and turning dropped audio files into
// clips and dropped pictures into a visual sampler's clips.

#include "PlaylistComponent.h"
#include "SongDrop.h"
#include "model/VisualSampler.h"
#include "visual/MediaCache.h"

#include <algorithm>
#include <cmath>

namespace carve::app
{

namespace
{
    // What can be dropped on the grid. Deliberately the formats JUCE reads out
    // of the box, which is also all a wave clip can play: registerBasicFormats
    // is what both the peak reader and the model's length probe use.
    bool isAudioFile (const juce::String& path)
    {
        return juce::File (path).hasFileExtension ("wav;aiff;aif;flac;ogg;mp3;m4a;caf");
    }
} // namespace

//==============================================================================
// Dropping audio files

bool PlaylistComponent::isInterestedInFileDrag (const juce::StringArray& files)
{
    // A file lands at a point in the song, and the rack is not the song.
    if (rackMode)
        return false;

    // Audio dropped along with a UST is that song's backing, the window's to
    // take: let go here it would be a clip wherever the pointer is.
    if (songdrop::isUstDrop (files))
        return false;

    for (const auto& path : files)
        if (isAudioFile (path) || visual::MediaCache::isSupported (juce::File (path)))
            return true;

    return false;
}

bool PlaylistComponent::isPictureDrop (const juce::StringArray& files)
{
    bool anyPicture = false;

    for (const auto& path : files)
    {
        if (isAudioFile (path))
            return false;

        anyPicture = anyPicture || visual::MediaCache::isSupported (juce::File (path));
    }

    return anyPicture;
}

std::optional<PlaylistComponent::FileDropTarget> PlaylistComponent::fileDropTargetFor (juce::Point<float> position,
                                                                                      bool pictures) const
{
    if (inLabelBand (position) || headerBounds().contains (position))
        return std::nullopt;

    const auto numRows = song.getNumGenerators();

    // The whole row band, lane included: files aimed at an expanded audio
    // row's lane still mean that row.
    const auto row = rowAt (position.y);

    FileDropTarget target;
    target.pictures = pictures;
    // On the fine grid, pictures and audio alike (a sample is placed against
    // what it sounds with, which is rarely a bar line), or where the pointer
    // is while Alt is held. A file drag carries no modifiers of its own, so
    // they are asked of the system.
    target.startBeats = nearestFree (xToBeat (position.x), juce::ModifierKeys::getCurrentModifiersRealtime());

    // Only an audio generator's row can hold audio files, and only a visual
    // sampler's pictures; a drop anywhere else makes one. The preview still
    // follows the pointer, so the drop looks like it lands where it was aimed.
    if (row >= 0 && row < numRows
         && (pictures ? song.getGenerator (row).isVisualSampler() : song.getGenerator (row).isAudio()))
        target.row = row;

    target.ghostRow = target.row >= 0 ? target.row
                                      : juce::jlimit (0, std::max (0, numRows - 1), row);
    return target;
}

void PlaylistComponent::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
}

void PlaylistComponent::fileDragMove (const juce::StringArray& files, int x, int y)
{
    draggingPictures = isPictureDrop (files);
    const auto target = fileDropTargetFor ({ (float) x, (float) y }, draggingPictures);

    if (target.has_value() != fileDropTarget.has_value()
         || (target && (target->row != fileDropTarget->row
                         || target->ghostRow != fileDropTarget->ghostRow
                         || std::abs (target->startBeats - fileDropTarget->startBeats) > beatTolerance)))
    {
        fileDropTarget = target;
        repaint();   // only on crossing into another slot, not on every move
    }
}

void PlaylistComponent::fileDragExit (const juce::StringArray&)
{
    fileDropTarget.reset();
    repaint();
}

void PlaylistComponent::filesDropped (const juce::StringArray& files, int x, int y)
{
    const auto target = fileDropTargetFor ({ (float) x, (float) y }, isPictureDrop (files));

    fileDropTarget.reset();
    repaint();

    if (! target)
        return;

    if (target->pictures)
    {
        std::vector<juce::File> pictures;

        for (const auto& path : files)
            if (visual::MediaCache::isSupported (juce::File (path)))
                pictures.emplace_back (path);

        dropPictures (pictures, *target);
        return;
    }

    std::vector<juce::File> audioFiles;
    for (const auto& path : files)
        if (isAudioFile (path))
            audioFiles.emplace_back (path);

    if (audioFiles.empty())
        return;

    // One transaction for the whole drop, generator and all, so a mistaken
    // drop is one undo away.
    undoManager.beginNewTransaction();

    // Held back until a file actually turns out to be readable, so a drop of
    // nothing but unreadable files doesn't leave an empty track behind.
    std::optional<model::Generator> generator;

    if (target->row >= 0)
        generator = song.getGenerator (target->row);

    auto playlist = song.getPlaylist();
    auto start = target->startBeats;
    std::vector<juce::ValueTree> placed;

    for (const auto& file : audioFiles)
    {
        const auto seconds = model::readAudioFileLengthSeconds (file);

        if (seconds <= 0.0)
            continue;   // nothing here we can read, so nothing to place

        if (! generator)
            generator = song.addGenerator (file.getFileNameWithoutExtension(),
                                           model::Generator::audioType, &undoManager);

        // How much grid the file covers depends on where it lands, so this is
        // recomputed as the search below moves it.
        auto lengthInBeats = [this, seconds] (double at)
        {
            return song.beatsFromSeconds (song.secondsFromBeats (at) + seconds) - at;
        };

        // Never stack, the same rule painting follows: slide past whatever the
        // row already holds rather than burying it.
        while (! isRangeFree (*generator, start, lengthInBeats (start)))
            start = nextBarAfter (start);

        const auto length = lengthInBeats (start);
        placed.push_back (playlist.addAudioClip (*generator, file, start, seconds, &undoManager).state);

        // Several files dropped at once lay out end to end, rounded up to the
        // bar so the next one still lands on the grid.
        const auto end = start + length;
        while (start < end - beatTolerance)
            start = nextBarAfter (start);
    }

    // Select what was placed: it is what the user will want to move or trim,
    // and it makes clear which row took the files.
    if (! placed.empty())
    {
        selectedClips = std::move (placed);
        selectionChanged();
    }

    if (generator && onSelectGenerator)
        onSelectGenerator (generator->getId());
}

void PlaylistComponent::dropPictures (const std::vector<juce::File>& pictures, const FileDropTarget& target)
{
    if (pictures.empty())
        return;

    // One transaction for the whole drop, the generator included.
    undoManager.beginNewTransaction();

    auto generator = target.row >= 0 ? std::optional (song.getGenerator (target.row))
                                     : std::optional (song.addGenerator ("Video", model::Generator::visualSamplerType,
                                                                         &undoManager));
    auto playlist = song.getPlaylist();
    auto start = target.startBeats;
    std::vector<juce::ValueTree> placed;

    for (const auto& file : pictures)
    {
        // A bar each, a picture to a bar being where a cut usually falls;
        // trimmed from there. Several land end to end.
        const auto length = barLengthAt (start);

        // Never stack: slide past what the row already holds.
        while (! isRangeFree (*generator, start, length))
            start += fineStep();

        placed.push_back (playlist.addVisualClip (*generator, file, start, length, &undoManager).state);
        start += length;
    }

    selectedClips = std::move (placed);
    selectionChanged();

    if (onSelectGenerator)
        onSelectGenerator (generator->getId());
}

} // namespace carve::app
