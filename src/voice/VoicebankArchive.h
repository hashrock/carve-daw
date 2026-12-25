#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <juce_core/juce_core.h>

#include "base/ZipReader.h"

namespace carve::voice::archive
{

// A UTAU voicebank handed over as the zip it is distributed in, unpacked by
// the app rather than by whatever the user had to hand.
//
// Unpackers that take its Shift_JIS names for another encoding turn every
// Japanese name into something else, the oto.ini then names recordings that
// are not there, and the bank sings nothing at all -- without an error
// anywhere (#166).

// The reading of the zip itself is base/ZipReader.h's.
using zip::Entry;
using zip::readEntries;
using zip::openEntry;
using zip::safeRelativePath;
using zip::isMacMetadata;

// The folder inside the zip that is the voicebank, as a path ending in '/'
// (empty for the zip's top): the deepest folder that holds every oto.ini in
// it, which is where Voicebank::load looks from. Empty, and `found` false,
// when there is no oto.ini at all. Mac metadata (__MACOSX/, ._ files) is not
// counted.
juce::String findBankRoot (const std::vector<Entry>&, bool& found);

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
