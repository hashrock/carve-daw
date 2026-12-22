#pragma once

#include <optional>

#include <juce_core/juce_core.h>

// One entry of the sound library's list (library.json), and the rules an
// entry must meet before the app will act on it. Kept apart from SoundLibrary
// itself, which downloads and installs, and free of everything but juce_core,
// so the tests can hold a list to those rules without a network or a window.
//
// The list arrives over the network, and what it says decides what is
// written to disk: a pack's id names a folder, its entry a path inside it,
// and its url what is downloaded and unpacked there. So each of those is
// checked here, once, as the list is read, and an entry that fails any of
// them is dropped as though the list had not named it.
namespace carve::app
{

enum class LibraryKind { voicebank, soundFont, sfz };

// What a pack is for, which the window groups the list by: a singer, an
// instrument family, or a General MIDI set of everything. The list names it
// ("category"); an entry without one, or with one this build does not know,
// falls back to its kind's (categoryOf). In the order the window shows them.
enum class LibraryCategory { voice, keys, guitar, bass, drums, multi, other };

struct LibraryPack
{
    juce::String id;
    LibraryKind kind = LibraryKind::voicebank;
    LibraryCategory category = LibraryCategory::voice;
    juce::String name, nameEn, version, author, homepage, description, licenseSummary, credit;
    juce::String entry;      // the voicebank folder, .sf2 or .sfz, relative to the pack's folder
    juce::URL url, readmeUrl;
    juce::int64 size = 0, installedSize = 0;
    juce::String sha256;     // lower-case hex, 64 digits

    // "足立レイ (Adachi Rei)", or the one name when the two are the same.
    juce::String displayName() const;

    // Nothing if the entry breaks any of the rules below.
    static std::optional<LibraryPack> fromVar (const juce::var&);
    juce::var toVar() const;
};

namespace library
{
    // A pack's id names its folder, so it is held to what a folder name can
    // safely be everywhere.
    bool isSafeId (const juce::String& id);

    // The entry, inside the pack's folder: relative, and never climbing out.
    bool isSafeRelativePath (const juce::String& path);

    // Where a pack or its README may be fetched from: https, so nobody on the
    // way can hand over something else -- the SHA-256 is in the list, and the
    // list is fetched over https too. Plain http only to this machine
    // (localhost, 127.0.0.1, [::1]), for serving a library built with
    // scripts/package-library.py --base-url http://localhost:8000 while
    // working on it.
    bool isAllowedUrl (const juce::String& url);

    // 64 hex digits, either case.
    bool isSha256 (const juce::String& text);

    // Every category, in the order the window shows them.
    inline constexpr LibraryCategory allCategories[] { LibraryCategory::voice, LibraryCategory::keys,
                                                       LibraryCategory::guitar, LibraryCategory::bass,
                                                       LibraryCategory::drums, LibraryCategory::multi,
                                                       LibraryCategory::other };

    // The category's name in library.json ("guitar").
    juce::String categoryName (LibraryCategory);

    // A pack's category: the one named, or else its kind's (a voicebank's is
    // voice, an SF2's multi, an SFZ's other).
    LibraryCategory categoryOf (LibraryKind, const juce::String& named);
}

} // namespace carve::app
