#pragma once

#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "MidiInputs.h"

namespace te = tracktion;

namespace carve::app
{

// The app's audio and MIDI devices, and the settings file they are kept in.
//
// Carve opens the sound card itself, with its own juce::AudioDeviceManager,
// rather than through tracktion's DeviceManager. Everything that plays goes
// on to it as a callback -- JUCE sums them: carve-core's playback
// (sync::CorePlayback), the browser's preview, and tracktion's graph, which
// no longer opens a device of its own. tracktion is driven through its
// HostedAudioDeviceInterface instead, the way a plugin build of it is: this
// hands it every block the card asks for, at the card's rate and size. So the
// device in the settings window is the one device, whichever engine plays
// the song, and tracktion going (M3) takes only that bridge with it.
//
// The settings are Carve's own file (AppSettings, beside tracktion's
// Settings.xml), not tracktion's: the console renderer drives tracktion
// with a hosted device too, and wrote "Hosted Device" over the GUI's device
// in the file the two shared. The first launch takes over what tracktion
// kept (takeOverFromTracktion): the device, the MIDI inputs switched off,
// the carve-core switch.
//
// Made after the engine, which must be built not to open a device
// (createEngine's hostedDevice), and gone before it.
class AudioDevices : private juce::ChangeListener
{
public:
    explicit AudioDevices (te::Engine&);
    ~AudioDevices() override;

    juce::AudioDeviceManager& getDeviceManager()  { return deviceManager; }
    MidiInputs& getMidiInputs()                   { return *midiInputs; }
    juce::PropertiesFile& getSettings()           { return settings; }

    // tracktion's half of what plays, as a callback on the device: for the
    // benchmark (CoreSongBench.cpp), which times it on its own.
    juce::AudioIODeviceCallback& getTracktionCallback();

    // The rate and block size the app's device runs at, for what renders
    // outside it at the same settings (export, bounce, Mix Check) and what
    // draws for it (the effect graphs). The defaults, 44.1kHz and 512, while
    // no device is open or no AudioDevices exists (the console renderer,
    // the tests), as tracktion's hosted device answered before a block came.
    static double currentSampleRate();
    static int currentBlockSize();

    // The device as juce::AudioDeviceManager::createStateXml has it.
    static constexpr const char* audioDeviceKey = "audioDevice";

    // Set once tracktion's settings have been read, so a device the user
    // later forgets is not brought back from them.
    static constexpr const char* takenOverKey = "takenOverFromTracktion";

    // What tracktion kept that Carve keeps now, copied into `carve` unless it
    // was done before. Separate so it can be tried on a pair of files.
    static void takeOverFromTracktion (juce::PropertiesFile& tracktionSettings, juce::PropertiesFile& carve);

private:
    struct TracktionBridge;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    te::Engine& engine;
    juce::PropertiesFile& settings;   // AppSettings'
    juce::AudioDeviceManager deviceManager;
    std::unique_ptr<TracktionBridge> tracktion;
    std::unique_ptr<MidiInputs> midiInputs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioDevices)
};

} // namespace carve::app
