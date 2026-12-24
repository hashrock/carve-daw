#pragma once

#include <memory>
#include <utility>

#include <juce_audio_devices/juce_audio_devices.h>

namespace carve::playground
{

// A sound card that plays nothing, for a story that shows the device settings:
// the page is the same on every machine, and no device of this one is opened.
class StandInAudioDevice final : public juce::AudioIODevice
{
public:
    static constexpr const char* name = "Speakers";

    StandInAudioDevice() : juce::AudioIODevice (name, "Stand-in") {}

    juce::StringArray getOutputChannelNames() override       { return { "L", "R" }; }
    juce::StringArray getInputChannelNames() override        { return {}; }
    juce::Array<double> getAvailableSampleRates() override   { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override      { return { 256 }; }
    int getDefaultBufferSize() override                      { return 256; }

    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override
    {
        opened = true;
        return {};
    }

    void close() override
    {
        stop();
        opened = false;
    }

    bool isOpen() override  { return opened; }

    void start (juce::AudioIODeviceCallback* newCallback) override
    {
        callback = newCallback;

        if (callback != nullptr)
            callback->audioDeviceAboutToStart (this);
    }

    void stop() override
    {
        if (auto* was = std::exchange (callback, nullptr))
            was->audioDeviceStopped();
    }

    bool isPlaying() override                                 { return callback != nullptr; }
    juce::String getLastError() override                      { return {}; }
    int getCurrentBufferSizeSamples() override                { return 256; }
    double getCurrentSampleRate() override                    { return 48000.0; }
    int getCurrentBitDepth() override                         { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return 3; }
    juce::BigInteger getActiveInputChannels() const override  { return 0; }
    int getOutputLatencyInSamples() override                  { return 0; }
    int getInputLatencyInSamples() override                   { return 0; }

    struct Type final : juce::AudioIODeviceType
    {
        Type() : juce::AudioIODeviceType ("Stand-in") {}

        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool wantInputNames) const override
        {
            return wantInputNames ? juce::StringArray() : juce::StringArray (name);
        }
        int getDefaultDeviceIndex (bool) const override  { return 0; }
        int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
        {
            return device != nullptr && ! asInput ? 0 : -1;
        }
        bool hasSeparateInputsAndOutputs() const override  { return true; }
        juce::AudioIODevice* createDevice (const juce::String& output, const juce::String&) override
        {
            return output == name ? new StandInAudioDevice() : nullptr;
        }
    };

private:
    juce::AudioIODeviceCallback* callback = nullptr;
    bool opened = false;
};

// A manager with that device open and no other type. From its constructor on:
// one asked anything before it has a type looks up this machine's.
struct StandInAudioDevices : juce::AudioDeviceManager
{
    StandInAudioDevices()
    {
        addAudioDeviceType (std::make_unique<StandInAudioDevice::Type>());
        initialiseWithDefaultDevices (0, 2);
    }
};

} // namespace carve::playground
