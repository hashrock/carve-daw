#pragma once

#include <juce_core/juce_core.h>

#include "plugins/PluginHost.h"

namespace carve
{

// The name the settings folder is derived from (tracktion derived it from the
// name its Engine was built with, and Carve keeps the same folder), so this
// is what decides where the scanned plugin list, device setup and the rest
// are kept. The GUI and the renderer are one application and must agree:
// when they passed different names they silently kept separate stores, and a
// plugin list built by "carve-render --scan" was invisible to the GUI.
inline constexpr const char* applicationName = "Carve DAW";

// The app was called Orionish TE before, and the settings folder is derived
// from the name -- so a rename would silently orphan the scanned plugin list,
// the blacklist that keeps a crashing plugin out, and the device setup.
// Moved once, only when there is nothing in the new place to overwrite.
inline void migrateSettingsFromFormerName()
{
    auto library = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
    auto current = library.getChildFile (applicationName);
    auto former = library.getChildFile ("Orionish TE");

    if (! current.exists() && former.isDirectory())
        former.copyDirectoryTo (current);
}

// The scanned third-party plugins (plugins/PluginHost.h), restored from the
// settings folder; hold the returned pointer for as long as plugins are
// hosted. Scans run in a child process where there is a message loop to
// talk to one (the app); the console renderer scans in-process.
inline plugins::PluginHost::Ptr startPluginHost (bool scanPluginsOutOfProcess)
{
    migrateSettingsFromFormerName();

    plugins::PluginHost::Ptr host;
    host->restore (juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                       .getChildFile (applicationName));   // AppSettings::getFolder's

    if (scanPluginsOutOfProcess)
        host->scanInChildProcess();

    return host;
}

} // namespace carve
