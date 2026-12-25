#pragma once

#include <memory>
#include <optional>
#include <vector>

#include <juce_core/juce_core.h>

// The zips singers' voices and pictures are handed out in, read by the app
// rather than by whatever the user had to hand.
//
// Most were made on Japanese Windows, which writes the names in Shift_JIS and
// does not set the flag that says a name is UTF-8. Unpackers that guess
// otherwise turn every Japanese folder and file name into something else
// (#166). The names are read here as text::decode reads any text.
namespace carve::zip
{

// One entry of the zip, with its name decoded: '/' between folders, no
// leading '/', and in NFC on Apple systems, where the oto.ini's names are
// compared with it. `index` is its place in the zip's directory.
//
// Read here rather than by juce::ZipFile, which takes every name as UTF-8
// (and asserts on each Shift_JIS one in a debug build).
struct Entry
{
    juce::String path;
    int index = 0;
    juce::int64 size = 0;              // unpacked
    bool isDirectory = false;

    // Where its data is, for openEntry.
    int method = 0;                    // 0 stored, 8 deflated; anything else is not read
    juce::int64 compressedSize = 0;
    juce::int64 localHeaderOffset = 0;
};

// The entries of the zip whose bytes these are: its central directory, read
// from the end of the data. Empty when it is not a zip this can read (no end
// of central directory record, a Zip64 archive, or a directory that runs off
// the end).
std::vector<Entry> readEntries (const juce::MemoryBlock& zipBytes);
std::vector<Entry> readEntries (const juce::File& zipFile);

// The unpacked bytes of one entry of `zipFile`, or nothing when its data
// cannot be found or is packed in a way this does not read.
std::unique_ptr<juce::InputStream> openEntry (const juce::File& zipFile, const Entry&);

// A path that stays inside the folder it is unpacked into, or empty: no
// absolute path, no drive letter or other colon, no "..", no part starting
// with ~ (a home folder to juce::File), no empty or "." part. Backslashes
// are folder separators, as Windows zips sometimes write them.
juce::String safeRelativePath (const juce::String& path);

// The same, whole, or nothing when it is over `limit` bytes unpacked: a small
// zip can hold gigabytes.
std::optional<juce::MemoryBlock> readEntry (const juce::File& zipFile, const Entry&, juce::int64 limit);

// Whether an entry is Mac metadata a zip made on a Mac carries along:
// __MACOSX/ and the ._ files beside each real one. Never unpacked.
bool isMacMetadata (const juce::String& path);

// The parts of a path, without empty ones from a trailing or doubled '/'.
juce::StringArray partsOf (const juce::String& path);

} // namespace carve::zip
