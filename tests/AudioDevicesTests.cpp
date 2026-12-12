// The app's devices are kept in Carve's own settings file (app/AudioDevices.h),
// taken over once from what tracktion kept in its Settings.xml.

#include <catch2/catch_test_macros.hpp>

#include "app/AppSettings.h"
#include "app/AudioDevices.h"
#include "app/CorePlaybackSettings.h"

namespace
{
std::unique_ptr<juce::PropertiesFile> settingsIn (const juce::File& file)
{
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = -1;
    return std::make_unique<juce::PropertiesFile> (file, options);
}

juce::XmlElement deviceSetup (const juce::String& type, const juce::String& output, const juce::String& input = {})
{
    juce::XmlElement setup ("DEVICESETUP");
    setup.setAttribute ("deviceType", type);
    setup.setAttribute ("audioOutputDeviceName", output);
    setup.setAttribute ("audioInputDeviceName", input);
    setup.setAttribute ("audioDeviceRate", 48000.0);
    setup.setAttribute ("audioDeviceBufferSize", 256);
    return setup;
}

juce::XmlElement midiInput (bool enabled)
{
    juce::XmlElement settings ("SETTINGS");
    settings.setAttribute ("enabled", enabled ? "1" : "0");
    return settings;
}

using carve::app::AudioDevices;
using carve::app::MidiInputs;
} // namespace

TEST_CASE ("The device, the MIDI inputs switched off and the engine switch are taken over from tracktion's settings",
           "[devices]")
{
    const juce::TemporaryFile tracktionFile (".xml"), carveFile (".settings");
    auto tracktion = settingsIn (tracktionFile.getFile());
    auto carve = settingsIn (carveFile.getFile());

    const auto setup = deviceSetup ("CoreAudio", "Speakers", "Headset Microphone");
    tracktion->setValue ("audio_device_setup", &setup);
    const auto on = midiInput (true), off = midiInput (false);
    tracktion->setValue ("midiin_Keys", &on);
    tracktion->setValue ("midiin_Pads", &off);
    tracktion->setValue (carve::app::corePlaybackSettingKey, true);

    AudioDevices::takeOverFromTracktion (*tracktion, *carve);

    const auto taken = carve->getXmlValue (AudioDevices::audioDeviceKey);
    REQUIRE (taken != nullptr);
    CHECK (taken->getStringAttribute ("deviceType") == "CoreAudio");
    CHECK (taken->getStringAttribute ("audioOutputDeviceName") == "Speakers");
    CHECK (taken->getIntAttribute ("audioDeviceBufferSize") == 256);
    // The app opens no input, whatever tracktion had.
    CHECK (taken->getStringAttribute ("audioInputDeviceName").isEmpty());

    CHECK (juce::StringArray::fromLines (carve->getValue (MidiInputs::offKey)) == juce::StringArray ("Pads"));
    CHECK (carve->getBoolValue (carve::app::corePlaybackSettingKey));

    // Once: a device chosen since is not put back by a second launch.
    const auto chosen = deviceSetup ("CoreAudio", "Interface");
    carve->setValue (AudioDevices::audioDeviceKey, &chosen);
    AudioDevices::takeOverFromTracktion (*tracktion, *carve);
    CHECK (carve->getXmlValue (AudioDevices::audioDeviceKey)->getStringAttribute ("audioOutputDeviceName") == "Interface");
}

// The console renderer drives tracktion with its hosted device and saved that
// in the file the app read too: it names nothing the app can open, so the app
// starts on the system's default instead.
TEST_CASE ("The console renderer's hosted device is not taken over", "[devices]")
{
    const juce::TemporaryFile tracktionFile (".xml"), carveFile (".settings");
    auto tracktion = settingsIn (tracktionFile.getFile());
    auto carve = settingsIn (carveFile.getFile());

    const auto setup = deviceSetup ("Hosted Device", "Hosted Device");
    tracktion->setValue ("audio_device_setup", &setup);

    AudioDevices::takeOverFromTracktion (*tracktion, *carve);

    CHECK_FALSE (carve->containsKey (AudioDevices::audioDeviceKey));
    CHECK_FALSE (carve->containsKey (MidiInputs::offKey));
    CHECK (carve->getBoolValue (AudioDevices::takenOverKey));
}

// The rest of what the app kept in tracktion's file -- the language, recent
// songs and media, folders, the update check -- moves to Carve's own once,
// even into a file that already took the devices over (#188); tracktion's own
// entries stay behind.
TEST_CASE ("The app's own settings are taken over from tracktion's settings once", "[devices]")
{
    using carve::app::AppSettings;

    const juce::TemporaryFile tracktionFile (".xml"), carveFile (".settings");
    auto tracktion = settingsIn (tracktionFile.getFile());
    auto carve = settingsIn (carveFile.getFile());

    tracktion->setValue ("language", "ja");
    tracktion->setValue ("recentSongs", "/songs/a.carve");
    tracktion->setValue ("generatorWindowSplit", true);
    tracktion->setValue ("knownPluginList64", "tracktion's own");
    carve->setValue (AudioDevices::takenOverKey, true);
    carve->setValue ("updateCheckAutomatic", true);
    tracktion->setValue ("updateCheckAutomatic", false);

    AppSettings::takeOverFromTracktion (*tracktion, *carve);

    CHECK (carve->getValue ("language") == "ja");
    CHECK (carve->getValue ("recentSongs") == "/songs/a.carve");
    CHECK (carve->getBoolValue ("generatorWindowSplit"));
    CHECK_FALSE (carve->containsKey ("knownPluginList64"));
    CHECK (carve->getBoolValue ("updateCheckAutomatic"));   // Carve's own already: kept
    CHECK (carve->getBoolValue (AppSettings::takenOverKey));

    // Once: a song list cleared since is not brought back.
    carve->removeValue ("recentSongs");
    AppSettings::takeOverFromTracktion (*tracktion, *carve);
    CHECK_FALSE (carve->containsKey ("recentSongs"));
}
