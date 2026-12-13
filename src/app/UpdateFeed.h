#pragma once

#include <optional>

#include <juce_core/juce_core.h>

// Telling the user a newer Carve DAW is out: the feed it is read from, and
// the rules for reading it and for when to ask. Free of everything but
// juce_core, as SoundLibraryPack is, so the tests can hold it to those rules
// without a network or a window. UpdateChecker fetches; MainComponent asks.
//
// The feed is website/update.json on the project's site, which the Pages
// workflow writes from the latest *published* GitHub Release
// (scripts/update-feed.py) -- so it never names a draft whose downloads are
// still being built, and a release needs nothing written by hand for it.
//
// This only tells: the user downloads and replaces the app as they first
// installed it. The feed lists each platform's file too ("downloads"), for a
// build that updates itself (Sparkle on the Mac, WinSparkle on Windows) or a
// feed of its own (an appcast) made by the same workflow; this check stays
// for the platforms and builds that would not.
//
// Not in the App Store builds (the Mac App Store and the iPad): the store
// updates those, and an app there may not offer to replace itself. See
// UpdateChecker.h's updates::available.
namespace carve::app::updates
{

inline constexpr const char* feedUrl = "https://hashrock.github.io/carve-daw/update.json";

// The settings file's keys (the engine's property storage).
//
// automaticKey is absent until the user has been asked once whether to check
// by themselves, then "1" or "0". Nothing is fetched before they answer, and
// nothing ever without one of the two: the privacy policy says the app goes
// online only when asked to.
inline constexpr const char* automaticKey = "updateCheckAutomatic";
inline constexpr const char* lastCheckKey = "updateCheckLastMs";
inline constexpr const char* skippedVersionKey = "updateSkippedVersion";

struct Release
{
    juce::String version;   // "1.0.0-alpha.1", as the tag is without its "v"

    // The release's page: what changed, and the files for every platform.
    // Where Download leads, rather than straight to a file, so the user sees
    // what they are getting and picks the file for how they installed.
    juce::URL page;
};

// The release the feed names. Nothing if the feed is not one
// this build can read: not JSON, a schema it does not know, no version, or a
// link that leads anywhere but the project's own pages (the feed decides what
// the Download button opens, so it is held to that).
std::optional<Release> parseFeed (const juce::String& json);

// Whether a link is one the feed may give: https, on the project's GitHub
// pages or its site.
bool isAllowedLink (const juce::String& url);

// Versions compared as semver orders them: the numbers part by part
// ("0.10.0" is after "0.9.0"; a missing part counts as 0), then a
// pre-release before the release it leads to, and pre-releases among
// themselves identifier by identifier (1.0.0-alpha.1 < 1.0.0-alpha.2 <
// 1.0.0-beta < 1.0.0). Negative, 0 or positive, as a is before, the same as,
// or after b.
//
// Builds up to 0.34.0 read a version differently: split at every dot, each
// part's leading digits as a number, so "1.0.0-alpha.1" was {1, 0, 0, 1}.
// They still see a pre-release as newer than themselves whenever its numbers
// are higher, which is all the feed needs from them.
int compareVersions (const juce::String& a, const juce::String& b);

// Whether to tell the user about `latest`: it is newer than what runs, and --
// unless they asked to check -- not the version they said to skip.
bool shouldOffer (const Release& latest, const juce::String& running, const juce::String& skipped, bool userAsked);

// Whether a check of its own is due: once a day at most, counted from the
// last one that reached the feed.
bool isDue (juce::int64 lastCheckMs, juce::int64 nowMs);

inline constexpr juce::int64 checkIntervalMs = 24LL * 60 * 60 * 1000;

} // namespace carve::app::updates
