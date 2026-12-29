#include "voice/VoicebankArchive.h"

#include "base/FileNames.h"
#include "voice/Voicebank.h"

namespace carve::voice::archive
{

using zip::partsOf;

juce::String findBankRoot (const std::vector<Entry>& entries, bool& found)
{
    found = false;
    juce::StringArray common;

    for (const auto& entry : entries)
    {
        if (entry.isDirectory || isMacMetadata (entry.path))
            continue;

        auto parts = partsOf (safeRelativePath (entry.path));

        if (parts.isEmpty() || ! parts[parts.size() - 1].equalsIgnoreCase ("oto.ini"))
            continue;

        parts.remove (parts.size() - 1);

        if (! found)
        {
            common = parts;
            found = true;
            continue;
        }

        int shared = 0;

        while (shared < common.size() && shared < parts.size() && common[shared] == parts[shared])
            ++shared;

        common.removeRange (shared, common.size() - shared);
    }

    return common.isEmpty() ? juce::String() : common.joinIntoString ("/") + "/";
}

InstallResult install (const juce::File& zipFile, const juce::File& parent,
                       const std::function<bool (double)>& progress)
{
    using Problem = InstallResult::Problem;

    const auto entries = readEntries (zipFile);

    if (entries.empty())
        return { {}, Problem::notAZip, zipFile.getFileName() };

    bool found = false;
    const auto root = findBankRoot (entries, found);

    if (! found)
        return { {}, Problem::noOtoIni, zipFile.getFileName() };

    // What is unpacked, and where to: the bank's folder and what is in it,
    // under paths relative to it. Everything else in the zip stays there.
    std::vector<std::pair<const Entry*, juce::String>> wanted;
    juce::int64 totalBytes = 0;
    juce::String listing;

    for (const auto& entry : entries)
    {
        if (entry.isDirectory || isMacMetadata (entry.path))
            continue;

        const auto safe = safeRelativePath (entry.path);

        if (safe.isEmpty() || ! safe.startsWith (root))
            continue;

        wanted.emplace_back (&entry, safe.substring (root.length()));
        totalBytes += entry.size;
        listing << safe << ":" << entry.size << "\n";
    }

    // What the zip holds, rather than where it was or when: the same bank
    // picked again, from another folder or another download, is found.
    // juce_core's hash rather than a cryptographic one: it tells banks apart,
    // it does not have to stand up to anyone making two collide.
    const auto signature = juce::String::toHexString (listing.hashCode64()) + "-" + juce::String (totalBytes);
    const auto signatureFileName = ".carve-voicebank-zip";

    for (const auto& existing : parent.findChildFiles (juce::File::findDirectories, false))
        if (existing.getChildFile (signatureFileName).loadFileAsString().trim() == signature)
            return { existing, Problem::none, {} };

    const auto rootName = partsOf (root);
    const auto baseName = nameInFolder (rootName.isEmpty() ? zipFile.getFileNameWithoutExtension()
                                                           : rootName[rootName.size() - 1],
                                        "Voicebank");

    if (! parent.createDirectory())
        return { {}, Problem::cannotCreate, parent.getFullPathName() };

    auto target = parent.getChildFile (baseName);

    for (int n = 2; target.exists(); ++n)
        target = parent.getChildFile (baseName + " " + juce::String (n));

    const auto staging = parent.getChildFile ("." + target.getFileName() + ".unpacking");
    staging.deleteRecursively();

    if (! staging.createDirectory())
        return { {}, Problem::cannotCreate, staging.getFullPathName() };

    auto fail = [&staging] (Problem problem, const juce::String& detail)
    {
        staging.deleteRecursively();
        return InstallResult { {}, problem, detail };
    };

    juce::int64 doneBytes = 0;

    for (const auto& [entry, relative] : wanted)
    {
        if (progress && ! progress (totalBytes > 0 ? (double) doneBytes / (double) totalBytes : 0.0))
            return fail (Problem::cancelled, {});

        const auto file = staging.getChildFile (relative);

        // safeRelativePath has already ruled out a way out; this is the
        // same promise checked against the file system's idea of it.
        if (! file.isAChildOf (staging))
            continue;

        const auto in = openEntry (zipFile, *entry);

        if (in == nullptr || ! file.getParentDirectory().createDirectory())
            return fail (Problem::cannotUnpack, relative);

        bool written = false;

        {
            juce::FileOutputStream out (file);

            if (out.openedOk() && out.writeFromInputStream (*in, -1) == entry->size)
            {
                out.flush();
                written = out.getStatus().wasOk();
            }
        }

        if (! written)
            return fail (Problem::cannotUnpack, relative);

        doneBytes += entry->size;
    }

    // Last, so a folder with it in is one that was unpacked whole.
    if (! staging.getChildFile (signatureFileName).replaceWithText (signature))
        return fail (Problem::cannotUnpack, signatureFileName);

    if (! staging.moveFileTo (target))
        return fail (Problem::cannotMove, target.getFullPathName());

    if (progress)
        progress (1.0);

    return { target, Problem::none, {} };
}

} // namespace carve::voice::archive
