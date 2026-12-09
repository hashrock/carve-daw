// The update feed's rules (src/app/UpdateFeed.h): what is read from it, which
// versions are newer, and when a check of its own is due.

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
}

TEST_CASE ("The update feed is read as scripts/update-feed.py writes it", "[updates]")
{
    const auto release = updates::parseFeed (feed ("0.33.0"));
    REQUIRE (release.has_value());
    CHECK (release->version == "0.33.0");
    CHECK (release->page.toString (false) == "https://github.com/hashrock/carve-daw/releases/tag/v0.33.0");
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
