#include "AudioInput.h"

#include "base/RealtimeScope.h"

namespace carve::app
{

AudioInput::AudioInput (juce::AudioDeviceManager& o, juce::PropertiesFile& s, sync::AudioRecorder& r)
    : output (o), settings (s), recorder (r)
{
}

AudioInput::~AudioInput()
{
    cancelPendingUpdate();
    onLost = nullptr;
    // The output is about to be closed with the rest: not opened again first.
    if (opened)
    {
        output.removeChangeListener (this);
        inputManager().removeChangeListener (this);
        inputManager().removeAudioCallback (this);
    }
}

juce::AudioDeviceManager& AudioInput::ownManager()
{
    if (own == nullptr)
        own = std::make_unique<juce::AudioDeviceManager>();
    return *own;
}

juce::StringArray AudioInput::getDeviceNames()
{
    if (oneSession)
        return {};
    auto* type = ownManager().getCurrentDeviceTypeObject();
    if (type == nullptr)
    {
        ownManager().getAvailableDeviceTypes();
        type = ownManager().getCurrentDeviceTypeObject();
    }
    if (type == nullptr)
        return {};
    type->scanForDevices();
    return type->getDeviceNames (true);
}

juce::String AudioInput::getDeviceName() const  { return settings.getValue (deviceKey); }

void AudioInput::setDeviceName (const juce::String& name)
{
    if (name == getDeviceName())
        return;
    settings.setValue (deviceKey, name);
    if (opened && ! oneSession)
    {
        close();
        if (open().failed() && onLost != nullptr)
            onLost();
    }
}

juce::String AudioInput::describe() const
{
    if (oneSession)
        return audioinput::portNames (true);
    if (own != nullptr)
        if (auto* device = own->getCurrentAudioDevice())
            return device->getName();
    return getDeviceName();
}

RecordingInput::Permission AudioInput::getPermission() const              { return audioinput::getPermission(); }
void AudioInput::askPermission (std::function<void (bool)> answered)      { audioinput::askPermission (std::move (answered)); }

juce::Result AudioInput::open()
{
    if (opened)
        return juce::Result::ok();

    juce::String error;
    if (oneSession)
    {
        auto setup = output.getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.setRange (0, 2, true);
        error = output.setAudioDeviceSetup (setup, false);
    }
    else
    {
        auto& manager = ownManager();
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        const auto names = getDeviceNames();
        const auto wanted = getDeviceName();
        // One that is not plugged in today gives way to the system's choice,
        // and is still the one chosen when it is back.
        if (names.contains (wanted))
            setup.inputDeviceName = wanted;
        else if (auto* type = manager.getCurrentDeviceTypeObject(); type != nullptr && ! names.isEmpty())
            setup.inputDeviceName = names[juce::jlimit (0, names.size() - 1, type->getDefaultDeviceIndex (true))];
        if (setup.inputDeviceName.isEmpty())
            return juce::Result::fail (TRANS ("No microphone or other audio input is connected."));

        setup.useDefaultInputChannels = false;
        setup.inputChannels.setRange (0, 2, true);
        // As the device already runs: other apps may be listening to it too.
        error = manager.setAudioDeviceSetup (setup, false);
    }

    auto& manager = inputManager();
    auto* device = manager.getCurrentAudioDevice();
    if (error.isEmpty() && (device == nullptr || device->getActiveInputChannels().isZero()))
        error = TRANS ("No microphone or other audio input is connected.");

    opened = true;
    if (error.isNotEmpty())
    {
        close();
        return juce::Result::fail (error);
    }

    openedAs = signature();
    manager.addAudioCallback (this);
    manager.addChangeListener (this);
    if (! oneSession)
        output.addChangeListener (this);
    return juce::Result::ok();
}

void AudioInput::close()
{
    if (! std::exchange (opened, false))
        return;

    cancelPendingUpdate();
    output.removeChangeListener (this);
    auto& manager = inputManager();
    manager.removeChangeListener (this);
    manager.removeAudioCallback (this);

    if (oneSession)
    {
        auto setup = output.getAudioDeviceSetup();
        setup.inputDeviceName.clear();
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        if (const auto error = output.setAudioDeviceSetup (setup, false); error.isNotEmpty())
            juce::Logger::writeToLog ("Audio device: " + error);
    }
    else
        manager.closeAudioDevice();
}

double AudioInput::getRate() const
{
    auto* device = opened ? inputManager().getCurrentAudioDevice() : nullptr;
    return device != nullptr ? device->getCurrentSampleRate() : 0.0;
}

int AudioInput::getNumChannels() const
{
    auto* device = opened ? inputManager().getCurrentAudioDevice() : nullptr;
    return device != nullptr ? device->getActiveInputChannels().countNumberOfSetBits() : 0;
}

sync::AudioRecorder::Alignment AudioInput::getAlignment() const
{
    return oneSession ? sync::AudioRecorder::Alignment::sameBlock : sync::AudioRecorder::Alignment::hostTime;
}

double AudioInput::getLatencySeconds() const
{
    if (oneSession)
        return audioinput::roundTripSeconds();

    double seconds = 0.0;
    if (auto* in = opened ? inputManager().getCurrentAudioDevice() : nullptr)
        seconds += audioinput::stampToAirSeconds (in->getName(), true);
    if (auto* out = output.getCurrentAudioDevice())
        seconds += audioinput::stampToAirSeconds (out->getName(), false);
    return seconds;
}

juce::String AudioInput::signature() const
{
    juce::String s;
    for (const juce::AudioDeviceManager* manager : std::initializer_list<const juce::AudioDeviceManager*> { &output, &inputManager() })
    {
        auto* device = manager->getCurrentAudioDevice();
        if (device == nullptr || ! device->isOpen())
            return {};
        s << device->getName() << "|" << device->getCurrentSampleRate() << "|";
    }
    if (oneSession)
        s << audioinput::portNames (true) << "|" << audioinput::portNames (false);
    return s;
}

void AudioInput::handleAsyncUpdate()
{
    if (! opened)
        return;
    if (const auto now = signature(); now.isEmpty() || now != openedAs)
    {
        openedAs = now;   // said once
        if (onLost != nullptr)
            onLost();
    }
}

void AudioInput::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                                                   int numSamples, const juce::AudioIODeviceCallbackContext& context)
{
    CARVE_REALTIME_SCOPE;
    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputs[ch], numSamples);

    // With one session it comes with the song's own block (CorePlayback's
    // tap): this callback is there for audioDeviceError.
    if (! oneSession)
        recorder.input (inputs, numInputs, numSamples, context.hostTimeNs != nullptr ? (double) *context.hostTimeNs : -1.0);
}

#if ! JUCE_MAC && ! JUCE_IOS
namespace audioinput
{
RecordingInput::Permission getPermission()                   { return RecordingInput::Permission::denied; }
void askPermission (std::function<void (bool)> answered)     { answered (false); }
double stampToAirSeconds (const juce::String&, bool)         { return 0.0; }
double roundTripSeconds()                                    { return 0.0; }
juce::String portNames (bool)                                { return {}; }
} // namespace audioinput
#endif

} // namespace carve::app
