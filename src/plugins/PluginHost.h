#pragma once

#include <memory>

#include <tracktion_engine/tracktion_engine.h>

namespace te = tracktion;

namespace carve::plugins
{

// Carve's own hold on third-party VST3 / AU plugins: the formats JUCE can
// load, and the list of plugins a scan has found. tracktion's PluginManager
// kept both before; Carve no longer asks it for either, so the engine's
// plugin code is one more thing that can go (carve-core/docs/README.md,
// 段階 2 の 10).
//
// One per process, shared: hold a PluginHost::Ptr for as long as it is used.
// The engine keeps one (EngineSetup.h), so in the app it lives as long as
// the engine does. Everything here runs on the message thread.
//
// A build that hosts no plugins (the App Store one) still has this, with no
// formats in it: nothing loads, and a list from another build's settings is
// never offered (the menus test CARVE_PLUGIN_HOSTING).
class PluginHost : private juce::ChangeListener
{
public:
    using Ptr = juce::SharedResourcePointer<PluginHost>;

    PluginHost();
    ~PluginHost() override;

    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;

    // Reads the list from Carve's own file in `settingsFolder` (where
    // Carve.settings is), and saves it there whenever it changes from then
    // on. The first time there is no file, the list is tracktion's, which it
    // kept in the same folder's Settings.xml, read as a file (no te::Engine):
    // a user who scanned with an older build does not scan again. Only the
    // first call reads; later ones (a second engine) do nothing.
    void restore (const juce::File& settingsFolder);

    // Writes the list now. The app need not: a change saves it (from the
    // message loop, which a console tool may never run).
    void save();

    // From now on, scans load each plugin in a child process -- this same
    // executable, started again -- rather than in this one. Many plugins
    // crash on load or unload, and in-process that takes the app down in
    // the middle of a scan; out of process it only puts the plugin on the
    // list's blacklist. The child must call runScannerIfChild first thing.
    void scanInChildProcess();

    // The file a scan names the plugin it is in the middle of, so that one
    // that crashed the last scan is skipped by the next.
    juce::File getDeadMansPedalFile() const;

    // An instance of the plugin `description` names. The plugin is looked up
    // in the scanned list first: an update can move it or change its version,
    // and a song keeps the description it had when the plugin was added.
    std::unique_ptr<juce::AudioPluginInstance> createInstance (const juce::PluginDescription& description,
                                                               double sampleRate, int blockSize,
                                                               juce::String& error);

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::File listFile;
    bool restored = false;

    JUCE_DECLARE_NON_COPYABLE (PluginHost)
};

// For the top of JUCEApplication::initialise: if this process is a scanner
// started by PluginHost::scanInChildProcess, it becomes one -- scanning what
// it is sent until its parent goes away -- and this returns true; the app
// must then start nothing else. Otherwise false, and nothing happened.
bool runScannerIfChild (const juce::String& commandLine);

} // namespace carve::plugins
