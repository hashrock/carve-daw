// File references: how a node names the file it plays, resolving that name
// against the song's folder, and the song-wide walks that find, refresh and
// relink the media a song refers to.

#include "SongModel.h"
#include "SongTree.h"

#include <functional>
#include <map>
#include <vector>

#include <juce_audio_formats/juce_audio_formats.h>

namespace carve::model
{

using namespace songtree;

//==============================================================================
// FileRef

juce::File FileRef::getFile (const juce::ValueTree& state)
{
    const auto path = state[ids::file].toString();

    // juce::File asserts on anything that isn't an absolute path, and a
    // hand-written song (or one whose paths were never resolved) can hold
    // whatever it likes here.
    return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
}

std::function<void (const juce::File&)>& FileRef::onFileReferenced()
{
    static std::function<void (const juce::File&)> callback;
    return callback;
}

std::function<juce::File (const juce::File&)>& FileRef::relocate()
{
    static std::function<juce::File (const juce::File&)> callback;
    return callback;
}

void FileRef::setFile (juce::ValueTree state, const juce::File& file, juce::UndoManager* um)
{
    if (auto& referenced = onFileReferenced())
        referenced (file);

    state.setProperty (ids::file, file.getFullPathName(), um);

    // Stale the moment the file changes; Song::saveToFile writes a fresh one
    // against whichever .carve the song ends up in.
    state.removeProperty (ids::relPath, um);
}

bool FileRef::hasFile (const juce::ValueTree& state)
{
    return state[ids::file].toString().isNotEmpty() || state[ids::relPath].toString().isNotEmpty();
}

juce::String FileRef::getFileName (const juce::ValueTree& state)
{
    // The absolute path when there is one, otherwise the relative one: the
    // name is the same in both, and either may be all a song has.
    auto path = state[ids::file].toString();

    if (path.isEmpty())
        path = state[ids::relPath].toString();

    // Split by hand rather than through juce::File, which asserts on a
    // relative path; a hand-written song can hold either separator.
    return path.fromLastOccurrenceOf ("/", false, false)
               .fromLastOccurrenceOf ("\\", false, false);
}

void FileRef::resolve (juce::ValueTree state, const juce::File& songDirectory)
{
    const auto relative = state[ids::relPath].toString();

    if (relative.isNotEmpty())
        if (const auto resolved = songDirectory.getChildFile (relative); resolved.exists())   // a file, or a voicebank's folder
        {
            state.setProperty (ids::file, resolved.getFullPathName(), nullptr);
            return;
        }

    // Neither place has it: the app may know where it went.
    const auto absolute = getFile (state);

    if (auto& where = relocate(); where != nullptr && absolute != juce::File() && ! absolute.exists())
        if (const auto moved = where (absolute); moved != juce::File() && moved.exists())
            state.setProperty (ids::file, moved.getFullPathName(), nullptr);
}

void FileRef::refresh (juce::ValueTree state, const juce::File& songDirectory)
{
    const auto file = getFile (state);

    if (file == juce::File())
        return;

    state.setProperty (ids::relPath, file.getRelativePathFrom (songDirectory), nullptr);
}

double readAudioFileLengthSeconds (const juce::File& file)
{
    if (! file.existsAsFile())
        return 0.0;

    // Built here rather than kept around: this runs once per file the user
    // drops, and a static one would be a shutdown-ordering problem for no gain.
    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr || reader->sampleRate <= 0.0)
        return 0.0;

    return (double) reader->lengthInSamples / reader->sampleRate;
}

void Song::forEachMediaNode (const std::function<void (juce::ValueTree)>& visit) const
{
    for (const auto& generator : getGenerators())
        for (const auto& sound : generator.getSounds())
            visit (sound.state);

    for (const auto& clip : getPlaylist().getAudioClips())
        visit (clip.state);

    for (const auto& clip : getPlaylist().getVisualClips())
        visit (clip.state);
}

void Song::resolveMediaPaths (const juce::File& songFile) const
{
    const auto directory = songFile.getParentDirectory();
    forEachMediaNode ([&directory] (juce::ValueTree node) { FileRef::resolve (node, directory); });
}

void Song::refreshMediaPaths (const juce::File& songFile) const
{
    const auto directory = songFile.getParentDirectory();
    forEachMediaNode ([&directory] (juce::ValueTree node) { FileRef::refresh (node, directory); });
}

std::vector<juce::ValueTree> Song::findMissingMedia() const
{
    std::vector<juce::ValueTree> missing;

    forEachMediaNode ([&missing] (const juce::ValueTree& node)
    {
        // A voicebank is a folder; everything else names a file.
        if (const auto file = FileRef::getFile (node);
            FileRef::hasFile (node) && ! file.existsAsFile() && ! file.isDirectory())
            missing.push_back (node);
    });

    return missing;
}

int Song::relinkMissingMedia (const juce::File& folder, juce::UndoManager* um) const
{
    const auto missing = findMissingMedia();

    if (missing.empty() || ! folder.isDirectory())
        return 0;

    // One walk of the folder for every name rather than one walk per name:
    // a sample library is large, and a song can be missing dozens of files.
    std::map<juce::String, juce::File> found;
    size_t stillToFind = 0;

    for (const auto& node : missing)
        if (found.emplace (FileRef::getFileName (node), juce::File()).second)
            ++stillToFind;

    // Folders too: a voicebank is one.
    for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*", juce::File::findFilesAndDirectories))
    {
        if (stillToFind == 0)
            break;

        const auto file = entry.getFile();
        auto it = found.find (file.getFileName());

        if (it != found.end() && it->second == juce::File())
        {
            it->second = file;
            --stillToFind;
        }
    }

    int relinked = 0;

    // By value: the wrapper is a handle onto shared state, and setFile needs
    // a non-const tree.
    for (auto node : missing)
    {
        const auto it = found.find (FileRef::getFileName (node));

        if (it == found.end() || it->second == juce::File())
            continue;

        FileRef::setFile (node, it->second, um);
        ++relinked;
    }

    return relinked;
}

} // namespace carve::model
