#pragma once

#include <memory>

#include <juce_data_structures/juce_data_structures.h>

namespace carve::app
{

// The app's settings file, Carve.settings, and the folder it and the app's
// other settings files (the windows', the browser's, the presets) live in.
//
// The app kept these in tracktion's Settings.xml, through the engine's
// PropertyStorage, until tracktion went (M3): the language, the recent songs
// and media, the folders last used, the update check, the generator window's
// layout. The first launch with this file copies them over
// (takeOverFromTracktion); tracktion's file is left as it was, so an older
// build still finds its own.
//
// One per app, made before anything reads a setting -- the language is read
// before the first window exists -- and gone after everything that writes
// one. Code that has no reference to hand reaches it through get().
class AppSettings
{
public:
    AppSettings();
    ~AppSettings();

    juce::PropertiesFile& getFile()  { return *file; }

    // The app's settings while one exists; otherwise (a test, the console
    // renderer) one opened on first use of its folder and kept until the
    // process ends.
    static juce::PropertiesFile& get();

    // Where the settings files go: the user's Library/Application Support
    // "Carve DAW" folder, beside tracktion's Settings.xml, unless
    // useFolder() moved it (the UI playground, which must not touch the
    // user's own).
    static juce::File getFolder();
    static void useFolder (const juce::File&);

    static constexpr const char* fileName = "Carve.settings";

    // Set once tracktion's settings have been read, so a setting the user
    // later clears is not brought back from them. Not AudioDevices'
    // takenOverKey: a file that already took the devices over (#188) still
    // has the rest to take.
    static constexpr const char* takenOverKey = "takenOverAppSettingsFromTracktion";

    // The settings the app kept in tracktion's file, copied into `carve`
    // unless they were before. Separate so it can be tried on a pair of files.
    static void takeOverFromTracktion (juce::PropertiesFile& tracktionSettings, juce::PropertiesFile& carve);

    // tracktion's file, as the engine's PropertyStorage opens it.
    static std::unique_ptr<juce::PropertiesFile> openTracktionSettings();

private:
    std::unique_ptr<juce::PropertiesFile> file;

    JUCE_DECLARE_NON_COPYABLE (AppSettings)
};

} // namespace carve::app
