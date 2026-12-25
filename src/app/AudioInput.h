#pragma once

#include <functional>
#include <memory>

#include <juce_audio_devices/juce_audio_devices.h>

#include "sync/AudioRecorder.h"

namespace carve::app
{

// What a recording asks of the microphone, or whatever is plugged in: an
// interface, so the way a recording goes can be tried without a device.
class RecordingInput
{
public:
    enum class Permission { undecided, allowed, denied };

    virtual ~RecordingInput() = default;

    virtual Permission getPermission() const = 0;
    // The system's own question. Answered on the message thread.
    virtual void askPermission (std::function<void (bool allowed)>) = 0;

    // From here what comes in goes to the recorder, until close().
    virtual juce::Result open() = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    // Whether opening or closing it stops what is playing for a moment: an
    // iPhone has one session for both ways.
    virtual bool interruptsPlayback() const = 0;

    // Of the open one.
    virtual double getRate() const = 0;
    virtual int getNumChannels() const = 0;
    virtual sync::AudioRecorder::Alignment getAlignment() const = 0;
    virtual double getLatencySeconds() const = 0;

    // The open input went away, or is not what it was: unplugged, another
    // rate, a call on the phone. What comes in after is of no use to a take.
    std::function<void()> onLost;
};

// The app's own. The output device is AudioDevices', opened without an input,
// and this leaves it so for as long as nothing is recorded.
//
//  - On the Mac the input is opened apart, with a device manager of its own.
//    One manager with two devices is JUCE's AudioIODeviceCombiner, which
//    writes past its buffer when a device does not take the block size asked
//    for, and drops sound as the two clocks drift.
//  - On iPhone and iPad there is one session: the output device is opened
//    again with its input, and again without it afterwards.
class AudioInput final : public RecordingInput,
                         private juce::AudioIODeviceCallback,
                         private juce::ChangeListener,
                         private juce::AsyncUpdater
{
public:
   #if JUCE_MAC || JUCE_IOS
    static constexpr bool available = true;
   #else
    static constexpr bool available = false;
   #endif
    static constexpr const char* deviceKey = "audioInputDevice";

    AudioInput (juce::AudioDeviceManager& output, juce::PropertiesFile&, sync::AudioRecorder&);
    ~AudioInput() override;

    // The inputs to choose from; none where the system chooses (iPhone, iPad).
    juce::StringArray getDeviceNames();
    // The one chosen, or empty for the system's own choice.
    juce::String getDeviceName() const;
    void setDeviceName (const juce::String&);
    // What is recorded from, by the name the system has for it.
    juce::String describe() const;

    Permission getPermission() const override;
    void askPermission (std::function<void (bool)>) override;
    juce::Result open() override;
    void close() override;
    bool isOpen() const override  { return opened; }
    bool interruptsPlayback() const override  { return oneSession; }
    double getRate() const override;
    int getNumChannels() const override;
    sync::AudioRecorder::Alignment getAlignment() const override;
    double getLatencySeconds() const override;

private:
   #if JUCE_IOS
    static constexpr bool oneSession = true;
   #else
    static constexpr bool oneSession = false;
   #endif

    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs, float* const* outputs, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override  { triggerAsyncUpdate(); }
    void changeListenerCallback (juce::ChangeBroadcaster*) override  { triggerAsyncUpdate(); }
    void handleAsyncUpdate() override;
    juce::AudioDeviceManager& inputManager()              { return oneSession ? output : *own; }
    const juce::AudioDeviceManager& inputManager() const  { return oneSession ? output : *own; }
    // The two devices as they are now; empty when either is not running.
    juce::String signature() const;

    juce::AudioDeviceManager& output;
    juce::PropertiesFile& settings;
    sync::AudioRecorder& recorder;
    std::unique_ptr<juce::AudioDeviceManager> own;   // made when first needed; never with oneSession
    juce::AudioDeviceManager& ownManager();
    bool opened = false;
    juce::String openedAs;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioInput)
};

// The system's side of it: AudioInput.mm on Apple's, AudioInput.cpp elsewhere.
namespace audioinput
{
RecordingInput::Permission getPermission();
void askPermission (std::function<void (bool)>);
// What lies between a block's time stamp and the air, for a device by its
// name: its own latency and its stream's, without buffers or the safety
// offset, which the stamp has counted already. JUCE's figure adds them all.
double stampToAirSeconds (const juce::String& deviceName, bool isInput);
// iPhone and iPad: the way round, from a block going out to it coming back in,
// and the ports sound comes in and goes out by.
double roundTripSeconds();
juce::String portNames (bool input);
} // namespace audioinput

} // namespace carve::app
