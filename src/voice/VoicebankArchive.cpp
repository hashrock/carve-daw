#include "voice/VoicebankArchive.h"

#include <algorithm>
#include <optional>

#include "voice/Voicebank.h"

#if JUCE_MAC || JUCE_IOS
 #include <CoreFoundation/CoreFoundation.h>
#endif

namespace carve::voice::archive
{

namespace
{
    juce::uint16 read16 (const juce::uint8* p)  { return (juce::uint16) (p[0] | (p[1] << 8)); }
    juce::uint32 read32 (const juce::uint8* p)  { return (juce::uint32) p[0] | ((juce::uint32) p[1] << 8)
                                                         | ((juce::uint32) p[2] << 16) | ((juce::uint32) p[3] << 24); }

    constexpr juce::uint32 endOfDirectorySignature = 0x06054b50;
    constexpr juce::uint32 directoryEntrySignature = 0x02014b50;
    constexpr size_t endOfDirectorySize = 22;
    constexpr size_t directoryEntrySize = 46;

    // Bit 11 of the general purpose flags: the name (and comment) is UTF-8.
    constexpr juce::uint16 utf8NameFlag = 1u << 11;

    // A zip without the flag has the names as whatever wrote it used; for a
    // voicebank that is Shift_JIS from Japanese Windows, or ASCII, or UTF-8
    // from a tool that forgot the flag -- decodeVoicebankText tells them
    // apart as it does for oto.ini.
    juce::String decodeName (const juce::uint8* bytes, size_t size, bool flaggedUtf8)
    {
        if (flaggedUtf8)
            return juce::String::fromUTF8 (reinterpret_cast<const char*> (bytes), (int) size);

        return decodeVoicebankText (juce::MemoryBlock (bytes, size));
    }

    // Composed, as oto.ini is written and Shift_JIS decodes to: a zip made on
    // a Mac stores names decomposed (が as か + ゛), and a name that differs
    // from the oto.ini's only in that is a recording that cannot be opened
    // on a file system that compares names byte for byte.
    juce::String composed (const juce::String& name)
    {
       #if JUCE_MAC || JUCE_IOS
        if (name.isEmpty())
            return name;

        auto cf = CFStringCreateMutableCopy (kCFAllocatorDefault, 0, name.toCFString());

        if (cf == nullptr)
            return name;

        CFStringNormalize (cf, kCFStringNormalizationFormC);
        const auto result = juce::String::fromCFString (cf);
        CFRelease (cf);
        return result;
       #else
        return name;
       #endif
    }

    // Where the end of central directory record starts: it is the last thing
    // in the file but for a comment of up to 64 KB.
    std::optional<size_t> findEndOfDirectory (const juce::uint8* data, size_t size)
    {
        if (size < endOfDirectorySize)
            return std::nullopt;

        const auto earliest = size > endOfDirectorySize + 0xffff ? size - endOfDirectorySize - 0xffff : 0;

        for (auto at = size - endOfDirectorySize + 1; at-- > earliest;)
            if (read32 (data + at) == endOfDirectorySignature)
                return at;

        return std::nullopt;
    }

    std::vector<Entry> parseDirectory (const juce::uint8* directory, size_t size, int count)
    {
        std::vector<Entry> entries;
        size_t at = 0;

        for (int i = 0; i < count; ++i)
        {
            if (at + directoryEntrySize > size || read32 (directory + at) != directoryEntrySignature)
                return {};

            const auto* header = directory + at;
            const auto flags = read16 (header + 8);
            const auto method = read16 (header + 10);
            const auto compressed = read32 (header + 20);
            const auto uncompressed = read32 (header + 24);
            const auto localOffset = read32 (header + 42);
            const size_t nameLength = read16 (header + 28);
            const size_t extraLength = read16 (header + 30);
            const size_t commentLength = read16 (header + 32);

            if (at + directoryEntrySize + nameLength > size)
                return {};

            auto name = decodeName (header + directoryEntrySize, nameLength, (flags & utf8NameFlag) != 0)
                            .replaceCharacter ('\\', '/');

            Entry entry;
            entry.index = i;
            entry.size = (juce::int64) uncompressed;
            entry.isDirectory = name.endsWithChar ('/');
            entry.path = composed (name.trimCharactersAtStart ("/"));
            entry.method = method;
            entry.compressedSize = (juce::int64) compressed;
            entry.localHeaderOffset = (juce::int64) localOffset;
            entries.push_back (std::move (entry));

            at += directoryEntrySize + nameLength + extraLength + commentLength;
        }

        return entries;
    }

    // The parts of a path, without empty ones from a trailing or doubled '/'.
    juce::StringArray partsOf (const juce::String& path)
    {
        auto parts = juce::StringArray::fromTokens (path, "/", "");
        parts.removeEmptyStrings();
        return parts;
    }
}

std::vector<Entry> readEntries (const juce::MemoryBlock& zipBytes)
{
    const auto* data = static_cast<const juce::uint8*> (zipBytes.getData());
    const auto size = zipBytes.getSize();
    const auto end = findEndOfDirectory (data, size);

    if (! end)
        return {};

    const int count = read16 (data + *end + 10);
    const auto directorySize = (size_t) read32 (data + *end + 12);
    const auto directoryOffset = (size_t) read32 (data + *end + 16);

    // 0xffff entries or a 0xffffffff offset mean the real ones are in a
    // Zip64 record, which a voicebank's zip has no need of.
    if (count == 0xffff || directoryOffset == 0xffffffff || directoryOffset > size
        || directorySize > size - directoryOffset)
        return {};

    return parseDirectory (data + directoryOffset, directorySize, count);
}

std::vector<Entry> readEntries (const juce::File& zipFile)
{
    // Only the end of the file: a voicebank's zip is hundreds of megabytes,
    // and its directory a few hundred kilobytes at the end of it.
    juce::FileInputStream in (zipFile);

    if (! in.openedOk())
        return {};

    const auto total = in.getTotalLength();
    const auto tailSize = (juce::int64) std::min<juce::int64> (total, (juce::int64) endOfDirectorySize + 0xffff);

    juce::MemoryBlock tail;
    in.setPosition (total - tailSize);

    if (in.readIntoMemoryBlock (tail, (juce::pointer_sized_int) tailSize) != (size_t) tailSize)
        return {};

    const auto* data = static_cast<const juce::uint8*> (tail.getData());
    const auto end = findEndOfDirectory (data, tail.getSize());

    if (! end)
        return {};

    const int count = read16 (data + *end + 10);
    const auto directorySize = (juce::int64) read32 (data + *end + 12);
    const auto directoryOffset = (juce::int64) read32 (data + *end + 16);

    if (count == 0xffff || directoryOffset == 0xffffffff || directoryOffset > total
        || directorySize > total - directoryOffset)
        return {};

    juce::MemoryBlock directory;
    in.setPosition (directoryOffset);

    if (in.readIntoMemoryBlock (directory, (juce::pointer_sized_int) directorySize) != (size_t) directorySize)
        return {};

    return parseDirectory (static_cast<const juce::uint8*> (directory.getData()), directory.getSize(), count);
}

std::unique_ptr<juce::InputStream> openEntry (const juce::File& zipFile, const Entry& entry)
{
    constexpr juce::uint32 localHeaderSignature = 0x04034b50;
    constexpr int localHeaderSize = 30;

    if (entry.method != 0 && entry.method != 8)
        return {};

    auto file = std::make_unique<juce::FileInputStream> (zipFile);

    if (! file->openedOk() || ! file->setPosition (entry.localHeaderOffset))
        return {};

    // The local header's name and extra field need not be the directory's
    // length, so the data starts where this one says.
    juce::uint8 header[localHeaderSize];

    if (file->read (header, localHeaderSize) != localHeaderSize || read32 (header) != localHeaderSignature)
        return {};

    const auto dataStart = entry.localHeaderOffset + localHeaderSize + read16 (header + 26) + read16 (header + 28);

    if (dataStart + entry.compressedSize > file->getTotalLength())
        return {};

    auto data = std::make_unique<juce::SubregionStream> (file.release(), dataStart, entry.compressedSize, true);

    if (entry.method == 0)
        return data;

    return std::make_unique<juce::GZIPDecompressorInputStream> (data.release(), true,
                                                                juce::GZIPDecompressorInputStream::deflateFormat,
                                                                entry.size);
}

juce::String safeRelativePath (const juce::String& path)
{
    const auto slashed = path.replaceCharacter ('\\', '/');

    if (slashed.startsWithChar ('/') || (slashed.length() >= 2 && slashed[1] == ':'))
        return {};

    const auto parts = partsOf (slashed);

    if (parts.isEmpty())
        return {};

    // A part starting with ~ is a home folder to juce::File (~ or ~user),
    // and one with a colon a drive or a stream on Windows: either way not a
    // name inside the folder. No voicebank needs one.
    for (const auto& part : parts)
        if (part == "." || part == ".." || part.startsWithChar ('~') || part.containsChar (':'))
            return {};

    return parts.joinIntoString ("/");
}

bool isMacMetadata (const juce::String& path)
{
    const auto parts = partsOf (path);
    return parts.contains ("__MACOSX") || parts.contains (".DS_Store")
        || (! parts.isEmpty() && parts[parts.size() - 1].startsWith ("._"));
}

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
    const auto baseName = juce::File::createLegalFileName (rootName.isEmpty() ? zipFile.getFileNameWithoutExtension()
                                                                              : rootName[rootName.size() - 1]);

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
