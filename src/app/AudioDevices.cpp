#include "AudioDevices.h"

#include "AppSettings.h"
#include "CorePlaybackSettings.h"

namespace carve::app
{

namespace
{
    // What the app opens: no input, ever (see EngineSetup.h on JUCE 8.0.6,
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
// tracktion's graph as one more callback on the app's device, through the
// interface tracktion offers hosts that own the device themselves.
struct AudioDevices::TracktionBridge final : juce::AudioIODeviceCallback
{
    explicit TracktionBridge (te::HostedAudioDeviceInterface& h) : hosted (h) {}

    void audioDeviceAboutToStart (juce::AudioIODevice* device) override
    {
        // Rebuilds tracktion's graph for the new rate and size when either
        // changed; tracktion's own getSampleRate and getBlockSize follow.
        hosted.prepareToPlay (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
    }

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* outputs, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        // tracktion writes the two channels it was given; anything past them
        // (a device opened with more, from an old setup) is silence rather
        // than whatever the driver left there.
        for (int channel = outputChannels; channel < numOutputs; ++channel)
            juce::FloatVectorOperations::clear (outputs[channel], numSamples);

        // A view of the device's own buffers: nothing allocated here.
        juce::AudioBuffer<float> buffer (outputs, juce::jmin (numOutputs, outputChannels), numSamples);
        hosted.processBlock (buffer, midi);

        // What tracktion sent its hosted MIDI output: nobody listens.
        midi.clear();
    }

    void audioDeviceStopped() override {}

    te::HostedAudioDeviceInterface& hosted;
    juce::MidiBuffer midi;
};

//==============================================================================
AudioDevices::AudioDevices (te::Engine& engineToUse)
    : engine (engineToUse), settings (AppSettings::get())
{
    // Before tracktion is pointed at the hosted device below: that writes
    // "Hosted Device" over the device tracktion had saved.
    if (auto tracktionSettings = AppSettings::openTracktionSettings())
        takeOverFromTracktion (*tracktionSettings, settings);

    auto& hosted = engine.getDeviceManager().getHostedAudioDeviceInterface();
    te::HostedAudioDeviceInterface::Parameters parameters;
    parameters.inputChannels = inputChannels;
    parameters.outputChannels = outputChannels;
    parameters.useMidiDevices = false;   // MIDI in is the app's own (MidiInputs)
    hosted.initialise (parameters);
    tracktion = std::make_unique<TracktionBridge> (hosted);

    const auto saved = withoutInput (settings.getXmlValue (audioDeviceKey));
    const auto error = deviceManager.initialise (inputChannels, outputChannels, saved.get(), true);

    if (error.isNotEmpty())
        juce::Logger::writeToLog ("Audio device: " + error);

    deviceManager.addAudioCallback (tracktion.get());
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
    deviceManager.removeAudioCallback (tracktion.get());
    deviceManager.closeAudioDevice();
    settings.saveIfNeeded();
}

juce::AudioIODeviceCallback& AudioDevices::getTracktionCallback()
{
    return *tracktion;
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

    // The carve-core switch, which picks the engine the device plays.
    if (tracktionSettings.containsKey (corePlaybackSettingKey) && ! carve.containsKey (corePlaybackSettingKey))
        carve.setValue (corePlaybackSettingKey, tracktionSettings.getBoolValue (corePlaybackSettingKey));

    carve.setValue (takenOverKey, true);
    carve.saveIfNeeded();
}

} // namespace carve::app
