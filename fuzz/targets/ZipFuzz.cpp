// A voicebank's zip, as the app unpacks one (src/voice/VoicebankArchive.h,
// #166): the central directory and its names (Shift_JIS or UTF-8, decided
// per name), the paths those names make, the folder that is the bank, each
// entry's data (stored or deflated, found through its local header), and the
// whole install into a scratch folder.
//
// The input is the zip. Install and openEntry read a file, so it is written
// to one first.

#include <fstream>

#include "FuzzSupport.h"
#include "voice/Voicebank.h"
#include "voice/VoicebankArchive.h"

using namespace carve;
namespace archive = carve::voice::archive;

namespace
{

// One per process (libFuzzer's -jobs run several), gone when it exits.
struct ScratchFolder
{
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                            .getChildFile ("carve-fuzz-zip-" + juce::String (juce::Time::currentTimeMillis())
                                           + "-" + juce::String (juce::Random::getSystemRandom().nextInt()));

    ScratchFolder()   { folder.createDirectory(); }
    ~ScratchFolder()  { folder.deleteRecursively(); }
};

const juce::File& scratchFolder()
{
    static const ScratchFolder scratch;
    return scratch.folder;
}

// What one entry unpacks to, read no further than `limit`: a zip says how
// big its entries are, and a small input can claim gigabytes.
juce::int64 unpackEntry (const juce::File& zip, const archive::Entry& entry, juce::int64 limit)
{
    const auto in = archive::openEntry (zip, entry);

    if (in == nullptr)
        return -1;

    char buffer[4096];
    juce::int64 total = 0;

    while (total < limit)
    {
        const auto got = in->read (buffer, (int) std::min<juce::int64> ((juce::int64) sizeof (buffer), limit - total));

        if (got <= 0)
            break;

        total += got;
    }

    return total;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput (const std::uint8_t* data, size_t size)
{
    if (size > 256 * 1024)
        return 0;

    const auto& scratch = scratchFolder();
    const auto zipFile = scratch.getChildFile ("input.zip");

    {
        std::ofstream out (zipFile.getFullPathName().toStdString(), std::ios::binary | std::ios::trunc);
        out.write (reinterpret_cast<const char*> (data), (std::streamsize) size);
    }

    // The directory read from memory and from the file is the same one.
    const auto entries = archive::readEntries (juce::MemoryBlock (data, size));
    const auto fromFile = archive::readEntries (zipFile);
    CARVE_FUZZ_CHECK (entries.size() == fromFile.size());

    juce::int64 claimed = 0;

    for (size_t i = 0; i < entries.size(); ++i)
    {
        const auto& entry = entries[i];
        CARVE_FUZZ_CHECK (entry.path == fromFile[i].path);
        CARVE_FUZZ_CHECK (entry.index == (int) i);
        CARVE_FUZZ_CHECK (entry.size >= 0 && entry.compressedSize >= 0);

        // A path it lets through never climbs out of the folder.
        if (const auto safe = archive::safeRelativePath (entry.path); safe.isNotEmpty())
        {
            const auto root = scratch.getChildFile ("unpacked");
            CARVE_FUZZ_CHECK (root.getChildFile (safe).isAChildOf (root));
            CARVE_FUZZ_CHECK (! safe.startsWithChar ('/'));
        }

        (void) archive::isMacMetadata (entry.path);

        if (i < 64)
            (void) unpackEntry (zipFile, entry, 1 << 20);

        claimed += entry.size;
    }

    bool found = false;
    const auto root = archive::findBankRoot (entries, found);
    CARVE_FUZZ_CHECK (root.isEmpty() || root.endsWithChar ('/'));

    // The install itself, when what the zip says it holds is small enough
    // to write out on every run. It leaves a whole bank or nothing.
    if (found && claimed < 4 * 1024 * 1024)
    {
        const auto installed = scratch.getChildFile ("installed");
        const auto result = archive::install (zipFile, installed);

        if (result.problem == archive::InstallResult::Problem::none)
        {
            CARVE_FUZZ_CHECK (result.folder.isAChildOf (installed));

            juce::String error;
            (void) voice::Voicebank::load (result.folder, error);
        }
        else
        {
            CARVE_FUZZ_CHECK (result.folder == juce::File());
        }

        for (const auto& child : installed.findChildFiles (juce::File::findDirectories, false, "*",
                                                           juce::File::FollowSymlinks::no))
            CARVE_FUZZ_CHECK (! child.getFileName().endsWith (".unpacking"));

        installed.deleteRecursively();
    }

    return 0;
}
