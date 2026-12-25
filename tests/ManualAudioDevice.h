#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

namespace carve::test
{

// A juce::AudioDeviceManager on a device that plays nothing by itself: each
// process() hands the callbacks put on the manager one block, as a sound
// card's driver would. What the checks drive carve-core's playback
// (sync::CorePlayback) with, block for block, at a rate and size of their
// choosing -- what tracktion's HostedAudioDeviceInterface did for them.
class ManualAudioDevices
{
public:
    // `numInputs`: a device opened both ways, with that many channels in.
    ManualAudioDevices (double rate, int blockSize, int numInputs = 0)
    {
        devices.addAudioDeviceType (std::make_unique<Type> (rate, blockSize, numInputs));
        devices.setCurrentAudioDeviceType (Type::typeName, true);
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.outputDeviceName = Type::typeName;
        setup.sampleRate = rate;
        setup.bufferSize = blockSize;
        setup.useDefaultOutputChannels = true;
        setup.useDefaultInputChannels = false;
        devices.initialise (0, 2, nullptr, false, Type::typeName, &setup);
    }

    juce::AudioDeviceManager& getDeviceManager()  { return devices; }

    // One block into `audio` (two channels), from whatever is on the device.
    // `hostTimeNs`: when it leaves the device, if the device says so;
    // `inputs`: what came in with it, from a device opened both ways.
    void process (juce::AudioBuffer<float>& audio, const std::uint64_t* hostTimeNs = nullptr,
                  const juce::AudioBuffer<float>* inputs = nullptr)
    {
        if (auto* device = dynamic_cast<Device*> (devices.getCurrentAudioDevice()))
            device->process (audio, hostTimeNs, inputs);
    }

    // The device comes back at another rate, as one does when the system's
    // sound settings change.
    void setRate (double rate)
    {
        if (auto* device = dynamic_cast<Device*> (devices.getCurrentAudioDevice()))
            device->setRate (rate);
    }

private:
    struct Device final : juce::AudioIODevice
    {
        Device (double r, int b, int i) : juce::AudioIODevice (Type::typeName, Type::typeName), rate (r), block (b), numInputs (i) {}

        juce::StringArray getOutputChannelNames() override       { return { "L", "R" }; }
        juce::StringArray getInputChannelNames() override        { return {}; }
        juce::Array<double> getAvailableSampleRates() override   { return { rate }; }
        juce::Array<int> getAvailableBufferSizes() override      { return { block }; }
        int getDefaultBufferSize() override                      { return block; }

        juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override
        {
            isOpenNow = true;
            return {};
        }
        void close() override                                    { stop(); isOpenNow = false; }
        bool isOpen() override                                   { return isOpenNow; }

        void start (juce::AudioIODeviceCallback* c) override
        {
            if (c != nullptr)
                c->audioDeviceAboutToStart (this);
            const juce::ScopedLock sl (lock);
            callback = c;
        }
        void stop() override
        {
            juce::AudioIODeviceCallback* was = nullptr;
            {
                const juce::ScopedLock sl (lock);
                was = std::exchange (callback, nullptr);
            }
            if (was != nullptr)
                was->audioDeviceStopped();
        }
        bool isPlaying() override                                { return callback != nullptr; }
        juce::String getLastError() override                     { return {}; }

        int getCurrentBufferSizeSamples() override               { return block; }
        double getCurrentSampleRate() override                   { return rate; }
        int getCurrentBitDepth() override                        { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { return 3; }
        juce::BigInteger getActiveInputChannels() const override  { return (1 << numInputs) - 1; }
        int getOutputLatencyInSamples() override                 { return 0; }
        int getInputLatencyInSamples() override                  { return 0; }

        void process (juce::AudioBuffer<float>& audio, const std::uint64_t* hostTimeNs, const juce::AudioBuffer<float>* inputs)
        {
            const juce::ScopedLock sl (lock);
            if (callback == nullptr)
            {
                audio.clear();
                return;
            }
            callback->audioDeviceIOCallbackWithContext (inputs != nullptr ? inputs->getArrayOfReadPointers() : nullptr,
                                                        inputs != nullptr ? inputs->getNumChannels() : 0,
                                                        audio.getArrayOfWritePointers(), audio.getNumChannels(),
                                                        audio.getNumSamples(), { hostTimeNs });
        }

        void setRate (double newRate)
        {
            auto* was = callback;
            stop();
            rate = newRate;
            start (was);
        }

        double rate;
        const int block;
        const int numInputs;
        bool isOpenNow = false;
        juce::CriticalSection lock;
        juce::AudioIODeviceCallback* callback = nullptr;
    };

    struct Type final : juce::AudioIODeviceType
    {
        static constexpr const char* typeName = "Carve Manual";

        Type (double r, int b, int i) : juce::AudioIODeviceType (typeName), rate (r), block (b), numInputs (i) {}

        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool wantInputNames) const override
        {
            return wantInputNames ? juce::StringArray() : juce::StringArray (typeName);
        }
        int getDefaultDeviceIndex (bool) const override  { return 0; }
        int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override  { return d != nullptr && ! asInput ? 0 : -1; }
        bool hasSeparateInputsAndOutputs() const override  { return true; }
        juce::AudioIODevice* createDevice (const juce::String& output, const juce::String&) override
        {
            return output == typeName ? new Device (rate, block, numInputs) : nullptr;
        }

        const double rate;
        const int block;
        const int numInputs;
    };

    juce::AudioDeviceManager devices;
};

} // namespace carve::test
