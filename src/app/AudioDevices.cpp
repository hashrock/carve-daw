#include "AudioDevices.h"

#include "AppSettings.h"

namespace carve::app
{

namespace
{
    // What the app opens: no input, ever (see docs/DEVELOPMENT.md on JUCE 8.0.6,
    // CoreAudio and a Bluetooth headset), and a stereo output.
    constexpr int inputChannels = 0;
    constexpr int outputChannels = 2;

    // The app's, while one exists.
    AudioDevices* live = nullptr;

    constexpr double defaultSampleRate = 44100.0;
    constexpr int defaultBlockSize = 512;

    // A saved device without its input: the app opens none, and a device
    // setup naming one would open it whatever the channel count asked for.
    std::unique_ptr<juce::XmlElement> withoutInput (std::unique_ptr<juce::XmlElement> setup)
    {
        if (setup != nullptr)
        {
            setup->setAttribute ("audioInputDeviceName", juce::String());
            setup->removeAttribute ("audioInputChannels");
        }

        return setup;
    }
} // namespace

//==============================================================================
AudioDevices::AudioDevices()
    : settings (AppSettings::get())
{
    // A device chosen in a version that kept it in tracktion's settings.
    if (auto tracktionSettings = AppSettings::openTracktionSettings())
        takeOverFromTracktion (*tracktionSettings, settings);

    const auto saved = withoutInput (settings.getXmlValue (audioDeviceKey));
    const auto error = deviceManager.initialise (inputChannels, outputChannels, saved.get(), true);

    if (error.isNotEmpty())
        juce::Logger::writeToLog ("Audio device: " + error);

    deviceManager.addChangeListener (this);

    midiInputs = std::make_unique<MidiInputs> (deviceManager, settings);
    live = this;
}

AudioDevices::~AudioDevices()
{
    if (live == this)
        live = nullptr;

    midiInputs.reset();
    deviceManager.removeChangeListener (this);
    deviceManager.closeAudioDevice();
    settings.saveIfNeeded();
}

double AudioDevices::currentSampleRate()
{
    if (live != nullptr)
        if (auto* device = live->deviceManager.getCurrentAudioDevice())
            if (const auto rate = device->getCurrentSampleRate(); rate > 0.0)
                return rate;

    return defaultSampleRate;
}

int AudioDevices::currentBlockSize()
{
    if (live != nullptr)
        if (auto* device = live->deviceManager.getCurrentAudioDevice())
            if (const auto size = device->getCurrentBufferSizeSamples(); size > 0)
                return size;

    return defaultBlockSize;
}

void AudioDevices::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // The device as the user last chose it. Nothing when nothing was ever
    // chosen: the default device then stays whatever the system's is.
    if (auto state = deviceManager.createStateXml())
        settings.setValue (audioDeviceKey, state.get());
}

void AudioDevices::takeOverFromTracktion (juce::PropertiesFile& tracktionSettings, juce::PropertiesFile& carve)
{
    if (carve.getBoolValue (takenOverKey, false))
        return;

    // The device. Not a "Hosted Device": that is the console renderer's, left
    // in the shared file by a check run, and names nothing the app can open.
    if (auto setup = tracktionSettings.getXmlValue ("audio_device_setup"))
        if (setup->getStringAttribute ("deviceType") != "Hosted Device"
            && ! carve.containsKey (audioDeviceKey))
            carve.setValue (audioDeviceKey, withoutInput (std::move (setup)).get());

    // The MIDI inputs switched off: tracktion keeps one entry per input it
    // has seen, under "midiin_" and the device's name.
    juce::StringArray off;
    const auto& all = tracktionSettings.getAllProperties();

    for (const auto& key : all.getAllKeys())
    {
        if (! key.startsWith ("midiin_"))
            continue;

        if (auto input = tracktionSettings.getXmlValue (key); input != nullptr && ! input->getBoolAttribute ("enabled", true))
            off.add (key.fromFirstOccurrenceOf ("midiin_", false, false));
    }

    if (! off.isEmpty() && ! carve.containsKey (MidiInputs::offKey))
        carve.setValue (MidiInputs::offKey, off.joinIntoString ("\n"));

    carve.setValue (takenOverKey, true);
    carve.saveIfNeeded();
}

} // namespace carve::app
