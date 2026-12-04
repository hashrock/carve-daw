#include "SongBundle.h"

#include <map>

namespace carve::model
{

namespace
{
    // Every node that names a file or a voicebank folder, in document order.
    std::vector<juce::ValueTree> mediaNodes (const Song& song)
    {
        std::vector<juce::ValueTree> nodes;

        for (const auto& generator : song.getGenerators())
            for (const auto& sound : generator.getSounds())
                nodes.push_back (sound.state);

        for (const auto& clip : song.getPlaylist().getAudioClips())
            nodes.push_back (clip.state);

        for (const auto& clip : song.getPlaylist().getVisualClips())
            nodes.push_back (clip.state);

        return nodes;
    }

    // Formats already compressed gain nothing from the zip's own.
    int compressionFor (const juce::String& path)
    {
        return juce::File::createFileWithoutCheckingPath (path)
                   .hasFileExtension ("png;jpg;jpeg;gif;mp3;m4a;ogg;flac;sf2;zip") ? 0 : 6;
    }
} // namespace

SongBundle planSongBundle (const Song& song)
{
    SongBundle bundle;
    const Song copy (song.state.createCopy());

    // Where each source went, and which names in Media/ are taken (by whom).
    std::map<juce::String, juce::String> placed;
    std::map<juce::String, juce::String> nameOwner;

    auto placeFor = [&] (const juce::String& sourceKey, const juce::String& fileName)
    {
        if (const auto found = placed.find (sourceKey); found != placed.end())
            return found->second;

        const auto stem = fileName.upToLastOccurrenceOf (".", false, false);
        const auto extension = fileName.contains (".") ? fileName.fromLastOccurrenceOf (".", true, false)
                                                       : juce::String();
        auto name = fileName;

        for (int n = 2; ; ++n)
        {
            const auto owner = nameOwner.find (name.toLowerCase());

            if (owner == nameOwner.end() || owner->second == sourceKey)
                break;

            name = (stem.isNotEmpty() ? stem : fileName) + " " + juce::String (n) + extension;
        }

        nameOwner[name.toLowerCase()] = sourceKey;
        return placed[sourceKey] = "Media/" + name;
    };

    for (auto node : mediaNodes (copy))
    {
        if (! FileRef::hasFile (node))
            continue;

        const auto file = FileRef::getFile (node);
        const auto fileName = FileRef::getFileName (node);

        if (fileName.isEmpty())
            continue;

        const bool present = file.existsAsFile() || file.isDirectory();
        const auto key = present ? file.getFullPathName() : "missing:" + fileName;
        const auto alreadyListed = placed.count (key) > 0;
        const auto path = placeFor (key, fileName);

        if (! alreadyListed)
        {
            if (file.isDirectory())
            {
                for (const auto& child : file.findChildFiles (juce::File::findFiles, true))
                    if (! child.isHidden())
                        bundle.files.push_back ({ child, path + "/" + child.getRelativePathFrom (file).replace ("\\", "/") });
            }
            else if (present)
            {
                bundle.files.push_back ({ file, path });
            }
            else
            {
                bundle.missing.add (fileName);
            }
        }

        node.removeProperty (ids::file, nullptr);
        node.setProperty (ids::relPath, path, nullptr);
    }

    bundle.songXml = copy.toXmlString();
    return bundle;
}

bool writeSongBundle (const SongBundle& bundle, const juce::String& name, juce::OutputStream& out, double* progress)
{
    const auto folder = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("Song"));
    const auto now = juce::Time::getCurrentTime();

    juce::ZipFile::Builder zip;
    zip.addEntry (std::make_unique<juce::MemoryInputStream> (bundle.songXml.toRawUTF8(),
                                                             bundle.songXml.getNumBytesAsUTF8(), true),
                  9, folder + "/" + folder + ".carve", now);

    for (const auto& entry : bundle.files)
        if (entry.source.existsAsFile())
            zip.addFile (entry.source, compressionFor (entry.pathInBundle), folder + "/" + entry.pathInBundle);

    return zip.writeToStream (out, progress);
}

} // namespace carve::model
