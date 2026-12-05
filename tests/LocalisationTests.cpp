// Which language the app starts in: CARVE_LANG, then the setting, then the
// system's. src/app/Localisation.h is JUCE core only, so it is tested here
// without the GUI.

#include <catch2/catch_test_macros.hpp>

#include "app/Localisation.h"

using namespace carve::app::localisation;

TEST_CASE ("With nothing set, the system's language decides", "[localisation]")
{
    CHECK (resolveLanguage (nullptr, {}, "ja-JP") == "ja-JP");
    CHECK (resolveLanguage (nullptr, {}, "en-GB") == "en-GB");
    CHECK (resolveLanguage (nullptr, "system", "ja") == "ja");
}

TEST_CASE ("The setting overrides the system", "[localisation]")
{
    CHECK (resolveLanguage (nullptr, "en", "ja-JP") == "en");
    CHECK (resolveLanguage (nullptr, "ja", "en-US") == "ja");
    CHECK (! wantsJapanese (resolveLanguage (nullptr, "en", "ja-JP")));
    CHECK (wantsJapanese (resolveLanguage (nullptr, "ja", "en-US")));
}

TEST_CASE ("CARVE_LANG overrides the setting and the system", "[localisation]")
{
    CHECK (resolveLanguage ("en", "ja", "ja-JP") == "en");
    CHECK (resolveLanguage ("ja", "en", "en-US") == "ja");
    CHECK (resolveLanguage ("ja", {}, "en-US") == "ja");
}

TEST_CASE ("An empty CARVE_LANG counts as unset", "[localisation]")
{
    CHECK (resolveLanguage ("", "ja", "en-US") == "ja");
    CHECK (resolveLanguage ("", {}, "en-US") == "en-US");
}

TEST_CASE ("An unknown stored value means System", "[localisation]")
{
    CHECK (choiceFromSetting ("fr") == Choice::system);
    CHECK (choiceFromSetting ({}) == Choice::system);
    CHECK (resolveLanguage (nullptr, "fr", "en-US") == "en-US");
}

TEST_CASE ("Each choice is stored as a value that reads back as itself", "[localisation]")
{
    for (auto choice : { Choice::system, Choice::english, Choice::japanese })
        CHECK (choiceFromSetting (settingValue (choice)) == choice);

    CHECK (settingValue (Choice::english) == "en");
    CHECK (settingValue (Choice::japanese) == "ja");
    CHECK (settingValue (Choice::system) == "system");
}
