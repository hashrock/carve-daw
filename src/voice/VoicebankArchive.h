#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

namespace carve::voice::archive
{

// A UTAU voicebank handed over as the zip it is distributed in, unpacked by
// the app rather than by whatever the user had to hand.
//
// Most voicebanks were zipped on Japanese Windows, which writes the names in
// Shift_JIS and does not set the flag that says a name is UTF-8. Unpackers
// that guess otherwise turn every Japanese folder and file name into
// something else, the oto.ini then names recordings that are not there, and
// the bank sings nothing at all -- without an error anywhere (#166). The
// names are read here as the bank's text files are (decodeVoicebankText):
// UTF-8 when flagged or valid as UTF-8, Shift_JIS (cp932) otherwise.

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

// The folder inside the zip that is the voicebank, as a path ending in '/'
// (empty for the zip's top): the deepest folder that holds every oto.ini in
// it, which is where Voicebank::load looks from. Empty, and `found` false,
// when there is no oto.ini at all. Mac metadata (__MACOSX/, ._ files) is not
// counted.
juce::String findBankRoot (const std::vector<Entry>&, bool& found);

// Whether an entry is Mac metadata a zip made on a Mac carries along:
// __MACOSX/ and the ._ files beside each real one. Never unpacked.
bool isMacMetadata (const juce::String& path);

struct InstallResult
{
    enum class Problem { none, notAZip, noOtoIni, cannotCreate, cannotUnpack, cannotMove, cancelled };

    juce::File folder;                 // the unpacked voicebank, when it worked
    Problem problem = Problem::none;
    juce::String detail;               // the file or folder the problem is about
};

// Unpacks the voicebank in `zipFile` into a new folder in `parent`, named
// after the bank's folder in the zip (or the zip, when the bank is its top),
// with " 2", " 3"... added where that name is taken. A zip unpacked there
// before is not unpacked again: its folder is handed back as it is.
// Unpacks into a staging folder first and moves it into place only when it
// is whole, so a failed or cancelled install leaves nothing behind.
// `progress` is told the fraction done and returns false to cancel.
InstallResult install (const juce::File& zipFile, const juce::File& parent,
                       const std::function<bool (double fraction)>& progress = {});

} // namespace carve::voice::archive
