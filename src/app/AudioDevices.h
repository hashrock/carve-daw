#pragma once

#include <memory>

#include <juce_audio_devices/juce_audio_devices.h>

#include "MidiInputs.h"

namespace carve::app
{

// The app's audio and MIDI devices, and the settings file they are kept in.
//
// Carve opens the sound card itself, with its own juce::AudioDeviceManager.
// Everything that plays goes on to it as a callback -- JUCE sums them:
// carve-core's playback (sync::CorePlayback) and the browser's preview.
//
// The settings are Carve's own file (AppSettings, beside tracktion's
// Settings.xml, which older versions kept them in). The first launch takes
// over what tracktion kept (takeOverFromTracktion): the device, the MIDI
// inputs switched off, the carve-core switch.
class AudioDevices : private juce::ChangeListener
{
public:
    AudioDevices();
    ~AudioDevices() override;

    juce::AudioDeviceManager& getDeviceManager()  { return deviceManager; }
    MidiInputs& getMidiInputs()                   { return *midiInputs; }
    juce::PropertiesFile& getSettings()           { return settings; }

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
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::PropertiesFile& settings;   // AppSettings'
    juce::AudioDeviceManager deviceManager;
    std::unique_ptr<MidiInputs> midiInputs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioDevices)
};

} // namespace carve::app
