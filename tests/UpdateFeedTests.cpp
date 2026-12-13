// The update feed's rules (src/app/UpdateFeed.h): what is read from it, which
// versions are newer, and when a check of its own is due.

#include <utility>

#include <catch2/catch_test_macros.hpp>

#include "app/UpdateFeed.h"

using namespace carve::app;

namespace
{
    juce::String feed (const juce::String& version, const juce::String& page = "https://github.com/hashrock/carve-daw/releases/tag/v0.33.0",
                       int schema = 1)
    {
        return "{ \"schema\": " + juce::String (schema) + ", \"version\": \"" + version + "\", \"page\": \"" + page
             + "\", \"downloads\": { \"mac\": \"https://github.com/hashrock/carve-daw/releases/download/v0.33.0/CarveDAW-0.33.0.dmg\" } }";
    }

    // compareVersions as builds up to 0.34.0 shipped it (git show
    // v0.34.0:src/app/UpdateFeed.cpp), copied so the feed's versions can be
    // held to what those builds will make of them: split at every dot, each
    // part's leading digits, and any part with more after them a pre-release.
    int compareAsShippedIn034 (const juce::String& a, const juce::String& b)
    {
        auto parts = [] (const juce::String& version)
        {
            std::pair<juce::Array<int>, bool> result { {}, false };

            for (const auto& token : juce::StringArray::fromTokens (version.trim().trimCharactersAtStart ("vV"), ".", {}))
            {
                const auto digits = token.initialSectionContainingOnly ("0123456789");
                result.first.add (digits.getIntValue());
                result.second = result.second || digits.length() != token.length();
            }

            return result;
        };

        const auto x = parts (a), y = parts (b);

        for (int i = 0; i < juce::jmax (x.first.size(), y.first.size()); ++i)
            if (x.first[i] != y.first[i])
                return x.first[i] < y.first[i] ? -1 : 1;

        if (x.second != y.second)
            return x.second ? -1 : 1;

        return 0;
    }
}

TEST_CASE ("The update feed is read as scripts/update-feed.py writes it", "[updates]")
{
    const auto release = updates::parseFeed (feed ("0.33.0"));
    REQUIRE (release.has_value());
    CHECK (release->version == "0.33.0");
    CHECK (release->page.toString (false) == "https://github.com/hashrock/carve-daw/releases/tag/v0.33.0");

    const auto alpha = updates::parseFeed (feed ("1.0.0-alpha.1"));
    REQUIRE (alpha.has_value());
    CHECK (alpha->version == "1.0.0-alpha.1");
}

TEST_CASE ("A feed this build cannot vouch for says nothing", "[updates]")
{
    CHECK_FALSE (updates::parseFeed ("").has_value());
    CHECK_FALSE (updates::parseFeed ("<html>404</html>").has_value());
    CHECK_FALSE (updates::parseFeed ("[1, 2]").has_value());

    // A schema it does not know may mean something it would misread.
    CHECK_FALSE (updates::parseFeed (feed ("0.33.0", "https://github.com/hashrock/carve-daw/releases/tag/v0.33.0", 2)).has_value());
    CHECK_FALSE (updates::parseFeed ("{ \"version\": \"0.33.0\", \"page\": \"https://github.com/hashrock/carve-daw/\" }").has_value());

    CHECK_FALSE (updates::parseFeed (feed ("")).has_value());
    CHECK_FALSE (updates::parseFeed (feed ("latest")).has_value());

    // Download opens the page, so it is held to the project's own.
    CHECK_FALSE (updates::parseFeed (feed ("0.33.0", "https://example.com/carve.dmg")).has_value());
    CHECK_FALSE (updates::parseFeed (feed ("0.33.0", "http://github.com/hashrock/carve-daw/releases")).has_value());
    CHECK_FALSE (updates::parseFeed (feed ("0.33.0", "https://github.com/hashrock/carve-daw/../../evil/x")).has_value());
    CHECK_FALSE (updates::parseFeed (feed ("0.33.0", "https://github.com/hashrock/carve-daw-fake/releases")).has_value());
    CHECK (updates::parseFeed (feed ("0.33.0", "https://hashrock.github.io/carve-daw/download.html")).has_value());
}

TEST_CASE ("Versions compare part by part, as numbers", "[updates]")
{
    CHECK (updates::compareVersions ("0.33.0", "0.32.0") > 0);
    CHECK (updates::compareVersions ("0.10.0", "0.9.0") > 0);
    CHECK (updates::compareVersions ("1.0", "0.99.99") > 0);
    CHECK (updates::compareVersions ("0.32", "0.32.0") == 0);
    CHECK (updates::compareVersions ("v0.32.0", "0.32.0") == 0);
    CHECK (updates::compareVersions ("0.32.0", "0.32.1") < 0);

    // A pre-release is before the release it leads to, and after the last.
    CHECK (updates::compareVersions ("0.33.0-beta", "0.33.0") < 0);
    CHECK (updates::compareVersions ("0.33.0-beta", "0.32.0") > 0);
    CHECK (updates::compareVersions ("0.33.0beta", "0.33.0") < 0);   // no dash, as older feeds could have
}

TEST_CASE ("Pre-releases order as semver has them", "[updates]")
{
    CHECK (updates::compareVersions ("1.0.0-alpha.1", "0.34.0") > 0);
    CHECK (updates::compareVersions ("0.34.0", "1.0.0-alpha.1") < 0);
    CHECK (updates::compareVersions ("1.0.0-alpha.1", "1.0.0-alpha.2") < 0);
    CHECK (updates::compareVersions ("1.0.0-alpha.2", "1.0.0") < 0);
    CHECK (updates::compareVersions ("1.0.0", "1.0.0-alpha.1") > 0);
    CHECK (updates::compareVersions ("1.0.0-alpha.1", "1.0.0-alpha.1") == 0);
    CHECK (updates::compareVersions ("v1.0.0-alpha.1", "1.0.0-alpha.1") == 0);
    CHECK (updates::compareVersions ("1.0.0-alpha.1", "1.0.1") < 0);

    // semver's own example: alpha < alpha.1 < alpha.beta < beta < beta.2 <
    // beta.11 < rc.1 < the release.
    const juce::StringArray ordered { "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta",
                                      "1.0.0-beta.2", "1.0.0-beta.11", "1.0.0-rc.1", "1.0.0" };

    for (int i = 0; i + 1 < ordered.size(); ++i)
    {
        INFO (ordered[i] << " < " << ordered[i + 1]);
        CHECK (updates::compareVersions (ordered[i], ordered[i + 1]) < 0);
        CHECK (updates::compareVersions (ordered[i + 1], ordered[i]) > 0);
    }

    // Build metadata is not part of the order.
    CHECK (updates::compareVersions ("1.0.0-alpha.1+abc", "1.0.0-alpha.1") == 0);
}

TEST_CASE ("Builds already out read 1.0.0-alpha.1 as newer than themselves", "[updates]")
{
    // The feed carries the version as the tag has it; 0.34.0 and before must
    // still be told about it.
    for (const auto* old : { "0.34.0", "0.33.0", "0.9.0" })
    {
        INFO (old);
        CHECK (compareAsShippedIn034 ("1.0.0-alpha.1", old) > 0);
    }
}

TEST_CASE ("A pre-release is offered to the release before it, and a release to its pre-releases", "[updates]")
{
    const updates::Release alpha { "1.0.0-alpha.1", juce::URL ("https://github.com/hashrock/carve-daw/releases/tag/v1.0.0-alpha.1") };
    CHECK (updates::shouldOffer (alpha, "0.34.0", {}, false));
    CHECK_FALSE (updates::shouldOffer (alpha, "1.0.0-alpha.1", {}, true));
    CHECK_FALSE (updates::shouldOffer (alpha, "1.0.0-alpha.2", {}, true));

    const updates::Release release { "1.0.0", juce::URL ("https://github.com/hashrock/carve-daw/releases/tag/v1.0.0") };
    CHECK (updates::shouldOffer (release, "1.0.0-alpha.1", {}, false));
    CHECK (updates::shouldOffer (release, "1.0.0-rc.1", "1.0.0-alpha.1", false));
}

TEST_CASE ("A newer version is offered unless it was skipped, and asked for even then", "[updates]")
{
    const updates::Release next { "0.33.0", juce::URL ("https://github.com/hashrock/carve-daw/releases/tag/v0.33.0") };

    CHECK (updates::shouldOffer (next, "0.32.0", {}, false));
    CHECK_FALSE (updates::shouldOffer (next, "0.33.0", {}, true));    // what runs
    CHECK_FALSE (updates::shouldOffer (next, "0.34.0", {}, true));    // a build ahead of the feed

    CHECK_FALSE (updates::shouldOffer (next, "0.32.0", "0.33.0", false));
    CHECK (updates::shouldOffer (next, "0.32.0", "0.33.0", true));
    CHECK (updates::shouldOffer (next, "0.32.0", "0.32.5", false));   // a skip is of one version
}

TEST_CASE ("A check of its own is due once a day", "[updates]")
{
    const juce::int64 day = updates::checkIntervalMs;
    const juce::int64 now = 1'800'000'000'000;

    CHECK (updates::isDue (0, now));                        // never checked
    CHECK_FALSE (updates::isDue (now - day / 2, now));
    CHECK (updates::isDue (now - day, now));
    CHECK (updates::isDue (now + day, now));                // a clock set back
}
