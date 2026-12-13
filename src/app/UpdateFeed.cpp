#include "UpdateFeed.h"

namespace carve::app::updates
{

namespace
{
    // The schema the feed's "schema" names. A feed that changes in a way an
    // older build would misread gets a new number, and those builds then say
    // nothing rather than something wrong.
    constexpr int knownSchema = 1;

    // A version split as semver does: the numbers before the pre-release,
    // and the pre-release's dot-separated identifiers ("1.0.0-alpha.1" is
    // {1, 0, 0} and {"alpha", "1"}). Build metadata after a "+" is dropped,
    // as semver ignores it. The pre-release starts at the first character
    // that is neither a digit nor a dot, with or without the dash, so the
    // "0.33.0beta" of older feeds still reads as a pre-release.
    struct Parts
    {
        juce::Array<int> numbers;
        juce::StringArray prerelease;
    };

    Parts partsOf (const juce::String& version)
    {
        const auto text = version.trim().trimCharactersAtStart ("vV").upToFirstOccurrenceOf ("+", false, false);
        const auto core = text.initialSectionContainingOnly ("0123456789.");
        auto rest = text.substring (core.length());

        if (rest.startsWithChar ('-'))
            rest = rest.substring (1);

        Parts parts;

        for (const auto& token : juce::StringArray::fromTokens (core, ".", {}))
            parts.numbers.add (token.getIntValue());

        // An empty pre-release ("1.0.0-") is still one: it is not the release.
        if (text.length() > core.length())
        {
            parts.prerelease = juce::StringArray::fromTokens (rest, ".", {});

            if (parts.prerelease.isEmpty())
                parts.prerelease.add ({});
        }

        return parts;
    }

    bool isNumeric (const juce::String& identifier)
    {
        return identifier.isNotEmpty() && identifier.containsOnly ("0123456789");
    }

    // Two pre-release identifiers, by semver's rule: numbers as numbers,
    // a number before a word, words in ASCII order.
    int compareIdentifiers (const juce::String& a, const juce::String& b)
    {
        const auto numericA = isNumeric (a), numericB = isNumeric (b);

        if (numericA && numericB)
        {
            const auto p = a.getLargeIntValue(), q = b.getLargeIntValue();
            return p == q ? 0 : (p < q ? -1 : 1);
        }

        if (numericA != numericB)
            return numericA ? -1 : 1;

        const auto order = a.compare (b);
        return order == 0 ? 0 : (order < 0 ? -1 : 1);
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

    // The release itself comes after every pre-release of it.
    if (x.prerelease.isEmpty() != y.prerelease.isEmpty())
        return x.prerelease.isEmpty() ? 1 : -1;

    for (int i = 0; i < juce::jmin (x.prerelease.size(), y.prerelease.size()); ++i)
        if (const auto order = compareIdentifiers (x.prerelease[i], y.prerelease[i]); order != 0)
            return order;

    // alpha before alpha.1: the one with more identifiers is later.
    return x.prerelease.size() == y.prerelease.size() ? 0 : (x.prerelease.size() < y.prerelease.size() ? -1 : 1);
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
