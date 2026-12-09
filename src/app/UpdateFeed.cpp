#include "UpdateFeed.h"

namespace carve::app::updates
{

namespace
{
    // The schema the feed's "schema" names. A feed that changes in a way an
    // older build would misread gets a new number, and those builds then say
    // nothing rather than something wrong.
    constexpr int knownSchema = 1;

    // A version's parts, and whether one ended in something other than digits.
    struct Parts
    {
        juce::Array<int> numbers;
        bool prerelease = false;
    };

    Parts partsOf (const juce::String& version)
    {
        Parts parts;

        for (const auto& token : juce::StringArray::fromTokens (version.trim().trimCharactersAtStart ("vV"), ".", {}))
        {
            const auto digits = token.initialSectionContainingOnly ("0123456789");
            parts.numbers.add (digits.getIntValue());

            if (digits.length() != token.length())
                parts.prerelease = true;
        }

        return parts;
    }
} // namespace

bool isAllowedLink (const juce::String& url)
{
    // No "..", so a prefix check cannot be walked out of.
    return ! url.contains ("..")
        && (url.startsWith ("https://github.com/hashrock/carve-daw/")
            || url.startsWith ("https://hashrock.github.io/carve-daw/"));
}

std::optional<Release> parseFeed (const juce::String& json)
{
    juce::var feed;

    if (juce::JSON::parse (json, feed).failed() || ! feed.isObject())
        return std::nullopt;

    if (! feed.hasProperty ("schema") || (int) feed["schema"] != knownSchema)
        return std::nullopt;

    Release release;
    release.version = feed["version"].toString().trim();

    // A version with no number in it at all compares as 0, and would never be
    // offered anyway; refusing it says the feed is broken.
    if (release.version.isEmpty() || ! release.version.containsAnyOf ("0123456789"))
        return std::nullopt;

    const auto page = feed["page"].toString();

    if (! isAllowedLink (page))
        return std::nullopt;

    release.page = juce::URL (page);
    return release;
}

int compareVersions (const juce::String& a, const juce::String& b)
{
    const auto x = partsOf (a), y = partsOf (b);

    for (int i = 0; i < juce::jmax (x.numbers.size(), y.numbers.size()); ++i)
    {
        const auto p = x.numbers[i], q = y.numbers[i];   // 0 past the end

        if (p != q)
            return p < q ? -1 : 1;
    }

    if (x.prerelease != y.prerelease)
        return x.prerelease ? -1 : 1;

    return 0;
}

bool shouldOffer (const Release& latest, const juce::String& running, const juce::String& skipped, bool userAsked)
{
    if (compareVersions (latest.version, running) <= 0)
        return false;

    return userAsked || skipped.isEmpty() || compareVersions (latest.version, skipped) != 0;
}

bool isDue (juce::int64 lastCheckMs, juce::int64 nowMs)
{
    // A clock set back puts the last check in the future; checking then is
    // better than never again until the clock catches up.
    return lastCheckMs <= 0 || nowMs - lastCheckMs >= checkIntervalMs || nowMs < lastCheckMs;
}

} // namespace carve::app::updates
