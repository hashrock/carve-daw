// Whether the sample browser is there when the app opens
// (src/app/SampleBrowser.h): not on a first run, and after that as it was left.

#include <catch2/catch_test_macros.hpp>

#include "app/AppSettings.h"
#include "app/SampleBrowser.h"

using namespace carve;

TEST_CASE ("The sample browser is away on a first run, then as it was left", "[browser]")
{
    const auto before = app::AppSettings::getFolder();
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("carve-browser-test", {});
    REQUIRE (folder.createDirectory());
    app::AppSettings::useFolder (folder);

    juce::AudioDeviceManager devices;
    const auto wasShown = [&devices] { return app::SampleBrowser (devices).wasShownLastSession(); };

    CHECK (! wasShown());

    // Opened once -- by its button, or a bounce that shows its file.
    {
        app::SampleBrowser browser (devices);
        browser.setVisible (false);   // as the app lays it out at first
        browser.setVisible (true);
    }
    CHECK (wasShown());

    {
        app::SampleBrowser browser (devices);
        browser.setVisible (true);
        browser.setVisible (false);
    }
    CHECK (! wasShown());

    app::AppSettings::useFolder (before);
    folder.deleteRecursively();
}
