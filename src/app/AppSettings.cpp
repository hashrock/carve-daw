#include "AppSettings.h"

#include <map>

namespace carve::app
{

namespace
{
    // The app's, while one exists.
    AppSettings* live = nullptr;

    juce::File& folderOverride()
    {
        static juce::File folder;
        return folder;
    }

    // The name tracktion's PropertyStorage derives its folder from: the
    // engine's application name, which was the app's. Spelled here, as the
    // folder is still read and written there.
    constexpr const char* folderName = "Carve DAW";

    std::unique_ptr<juce::PropertiesFile> openIn (const juce::File& folder, const char* name, int millisecondsBeforeSaving)
    {
        juce::PropertiesFile::Options options;
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.millisecondsBeforeSaving = millisecondsBeforeSaving;

        folder.createDirectory();
        return std::make_unique<juce::PropertiesFile> (folder.getChildFile (name), options);
    }

    // What the app wrote into tracktion's Settings.xml. tracktion's own
    // entries (devices, MIDI inputs, the plugin list, its own preferences)
    // stay behind: AudioDevices and PluginHost took over the ones Carve uses.
    const char* const appKeys[] = {
        "language",                      // Localisation.h
        "recentSongs",                   // MainComponent.cpp
        "lastSongDirectory",
        "songSaveFolder",
        "lastSampleDirectory",           // GeneratorController.cpp
        "lastSoundFontDirectory",
        "lastVoicebankDirectory",
        "lastVoicebankZipDirectory",
        "lastBreakDirectory",
        "recentSamples",
        "recentSoundFonts",
        "recentVoicebanks",
        "recentBreaks",
        "flipbookBackdrop",
        "flipbookPanelOnRight",
        "generatorWindowSplit",          // GeneratorSplit.h
        "generatorWindowInstCollapsed",
        "updateCheckAutomatic",          // UpdateFeed.h
        "updateCheckLastMs",
        "updateSkippedVersion",
    };
} // namespace

AppSettings::AppSettings()
    : file (openIn (getFolder(), fileName, 2000))
{
    if (auto tracktion = openTracktionSettings())
        takeOverFromTracktion (*tracktion, *file);

    live = this;
}

AppSettings::~AppSettings()
{
    file->saveIfNeeded();

    if (live == this)
        live = nullptr;
}

juce::PropertiesFile& AppSettings::get()
{
    if (live != nullptr)
        return live->getFile();

    // Saved as each value changes rather than on a timer: this one outlives
    // the message loop, and a timer still running at exit would be stopped
    // on a timer thread already gone.
    // One for each folder useFolder() names: a test that asks for its own
    // must not be given the one an earlier test, or nobody, asked for.
    static std::map<juce::String, std::unique_ptr<juce::PropertiesFile>> fallbacks;
    auto& fallback = fallbacks[getFolder().getFullPathName()];

    if (fallback == nullptr)
    {
        fallback = openIn (getFolder(), fileName, 0);

        if (auto tracktion = openTracktionSettings())
            takeOverFromTracktion (*tracktion, *fallback);
    }

    return *fallback;
}

juce::File AppSettings::getFolder()
{
    if (folderOverride() != juce::File())
        return folderOverride();

    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile (folderName);
}

void AppSettings::useFolder (const juce::File& folder)
{
    folderOverride() = folder;
}

std::unique_ptr<juce::PropertiesFile> AppSettings::openTracktionSettings()
{
    const auto settings = getFolder().getChildFile ("Settings.xml");

    if (! settings.existsAsFile())
        return nullptr;

    // Only read: a negative delay never saves on its own, and nothing here
    // changes a value, so the file is never written back.
    juce::PropertiesFile::Options options;
    options.storageFormat = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = -1;
    return std::make_unique<juce::PropertiesFile> (settings, options);
}

void AppSettings::takeOverFromTracktion (juce::PropertiesFile& tracktionSettings, juce::PropertiesFile& carve)
{
    if (carve.getBoolValue (takenOverKey, false))
        return;

    for (const auto* key : appKeys)
        if (tracktionSettings.containsKey (key) && ! carve.containsKey (key))
            carve.setValue (key, tracktionSettings.getValue (key));

    carve.setValue (takenOverKey, true);
    carve.saveIfNeeded();
}

} // namespace carve::app
