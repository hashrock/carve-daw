#include "HostedInstance.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "base/RealtimeScope.h"

namespace carve::plugins
{

namespace
{
    // tracktion's isAudioDataAlmostSilent, which its renderer flushed a
    // plugin until: the first, middle and loudest samples under 1/8000.
    bool almostSilent (const float* data, int num)
    {
        constexpr float threshold = 1.0f / 8000.0f;
        auto loud = [] (float v) { return v < -threshold || v > threshold; };
        const auto range = juce::FloatVectorOperations::findMinAndMax (data, num);
        const auto magnitude = std::max (std::abs (range.getStart()), std::abs (range.getEnd()));
        return ! (loud (data[0]) || loud (data[num / 2]) || loud (magnitude));
    }
} // namespace

//==============================================================================
// Where the song is, for a plugin that follows the tempo (a delay in note
// values, an arpeggiator). Kept from the last block rather than given each
// time, as some plugins ask from the message thread.
class HostedInstance::PlayHead : public juce::AudioPlayHead
{
public:
    void setBlock (double seconds, bool isPlaying)
    {
        time = seconds;
        playing = isPlaying;
    }

    void setDescriber (DescribeTime d, const void* by)
    {
        const juce::SpinLock::ScopedLockType lock (describerLock);
        describe = std::move (d);
        owner = by;
    }

    void clearDescriber (const void* by)
    {
        const juce::SpinLock::ScopedLockType lock (describerLock);
        if (owner == by)
        {
            describe = nullptr;
            owner = nullptr;
        }
    }

    juce::Optional<PositionInfo> getPosition() const override
    {
        const auto seconds = time.load();
        PositionInfo info;
        {
            const juce::SpinLock::ScopedLockType lock (describerLock);
            if (describe)
                describe (seconds, info);
        }
        info.setTimeInSeconds (seconds);
        info.setTimeInSamples ((juce::int64) std::llround (seconds * sampleRate.load()));
        info.setIsPlaying (playing.load());
        return info;
    }

    std::atomic<double> sampleRate { 44100.0 };

private:
    std::atomic<double> time { 0.0 };
    std::atomic<bool> playing { false };
    mutable juce::SpinLock describerLock;
    DescribeTime describe;
    const void* owner = nullptr;
};

//==============================================================================
HostedInstance::HostedInstance (const juce::PluginDescription& d, double sampleRate, int blockSize)
    : description (d)
{
    juce::String error;
    instance = host->createInstance (description, sampleRate > 0 ? sampleRate : 44100.0, blockSize > 0 ? blockSize : 512, error);

    if (instance == nullptr)
    {
        DBG ("Could not load " << description.name << ": " << error);
        return;
    }

    // Every bus a plugin offers, as tracktion's host had it: an instrument
    // with an optional input (Pianoteq's) sounds otherwise without it, and a
    // song was mixed hearing it this way.
    instance->enableAllBuses();
    supportsMpe = instance->supportsMPE();

    if (supportsMpe)
    {
        juce::MPEZoneLayout layout;
        layout.setLowerZone (15);
        mpeLayout = juce::MPEMessages::setZoneLayout (layout);
    }

    playHead = std::make_unique<PlayHead>();
    buildParameters();
    instance->addListener (this);
}

HostedInstance::~HostedInstance()
{
    cancelPendingUpdate();

    if (instance != nullptr)
    {
        instance->removeListener (this);
        instance->setPlayHead (nullptr);
    }

    parameters.clear();
    instance.reset();
}

void HostedInstance::buildParameters()
{
    // The ids ExternalPlugin gave them, so automation saved with it plays:
    // the parameter's own id where it has one, its index where not, and only
    // the automatable ones. A name used twice gets a number.
    std::map<juce::String, int> namesUsed;
    const auto& all = instance->getParameters();

    for (int i = 0; i < all.size(); ++i)
    {
        auto* parameter = all.getUnchecked (i);

        if (! parameter->isAutomatable())
            continue;

        auto name = parameter->getName (1024);

        if (name.isEmpty())
            name = "Unnamed";

        if (const auto count = ++namesUsed[name]; count > 1)
            name << " (" << count << ")";

        auto id = juce::String (i);

        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (parameter))
            id = withId->paramID;

        parameters.push_back ({ id, name, parameter });
    }
}

void HostedInstance::setValue (const Parameter& p, float value)
{
    if (p.parameter != nullptr && ! juce::exactlyEqual (p.parameter->getValue(), value))
        p.parameter->setValue (value);
}

//==============================================================================
juce::String HostedInstance::saveState() const
{
    if (instance == nullptr)
        return {};

    juce::MemoryBlock block;
    instance->getStateInformation (block);
    return block.isEmpty() ? juce::String() : block.toBase64Encoding();
}

void HostedInstance::restoreState (const juce::String& base64)
{
    if (instance == nullptr || base64.isEmpty())
        return;

    juce::MemoryBlock block;

    if (! block.fromBase64Encoding (base64) || block.isEmpty())
        return;

    instance->setStateInformation (block.getData(), (int) block.getSize());

    // Not every plugin says its parameters moved, and what mirrors them
    // (the window's knobs, the automation's base values) must not keep the values from
    // before: anything that writes them back would undo the state.
    if (onParametersChanged)
        onParametersChanged();
}

//==============================================================================
bool HostedInstance::addUser (const Format& f)
{
    const bool sizeChanged = ! format.sameSize (f);
    format = f;

    if (users++ == 0 || sizeChanged)
        initialise (f);

    return sizeChanged;
}

void HostedInstance::removeUser()
{
    jassert (users > 0);

    if (users <= 0)
        return;

    --users;

    if (users == 0)
        deinitialise();
}

void HostedInstance::initialiseAgain (const Format& f)
{
    format = f;
    deinitialise();
    initialise (f);
}

void HostedInstance::initialise (const Format& f)
{
    panicNeeded = false;

    for (auto& channel : activeNotes)
        channel.reset();

    if (instance == nullptr)
    {
        latencySeconds = 0.0;
        return;
    }

    // A render (an export, a bounce) runs as fast as it can rather than in
    // time, which some plugins do differently: a sampler that streams from
    // disk waits for its reads instead of dropping them. Said before
    // preparing, as a plugin may decide how to work there.
    renderingOffline = f.offline;
    instance->setNonRealtime (renderingOffline);

    // Prepared again only when the rate or block size changes: VST3 plugins
    // close their MIDI input on releaseResources and some never open it
    // again, so a synth would go silent.
    if (! prepared || ! juce::exactlyEqual (f.sampleRate, preparedRate) || f.blockSize != preparedBlock)
    {
        instance->prepareToPlay (f.sampleRate, f.blockSize);
        prepared = true;
        preparedRate = f.sampleRate;
        preparedBlock = f.blockSize;
    }

    latencySeconds = instance->getLatencySamples() / f.sampleRate;

    // Spelled out rather than jmax (1, ...): clang-tidy's analyser does not
    // see through jmax and takes the buffer below for one of no channels.
    const auto channels = std::max (getNumInputs(), getNumOutputs());
    scratch.setSize (channels > 0 ? channels : 1, f.blockSize);
    midi.ensureSize (4096);

    playHead->sampleRate = f.sampleRate;
    instance->setPlayHead (playHead.get());

    // Not here but before the first block: a plugin flushed straight after
    // prepareToPlay can come out of it otherwise than one flushed a moment
    // later (Pianoteq does), and tracktion's renderer flushed only once the
    // whole graph was prepared.
    startOverPending = renderingOffline;
}

void HostedInstance::deinitialise()
{
    if (instance == nullptr)
        return;

    instance->setPlayHead (nullptr);

    if (std::exchange (renderingOffline, false))
        instance->setNonRealtime (false);
}

void HostedInstance::setNonRealtime (bool nonRealtime)
{
    if (instance != nullptr)
        instance->setNonRealtime (nonRealtime);
}

void HostedInstance::reset()
{
    if (instance != nullptr)
        instance->reset();

    fresh = false;   // reset alone is not what startOver does
}

void HostedInstance::clearSound()
{
    if (instance == nullptr)
        return;

    fresh = false;
    instance->reset();

    // JUCE's reset does nothing to an Audio Unit, and AudioUnitReset leaves
    // some of them (Apple's AUMatrixReverb, DLSMusicDevice) with part of
    // their tail: initialised again, they have none. JUCE's reset of a VST3
    // plugin is that already, and releaseResources would close its MIDI
    // input (initialise).
    if (prepared && instance->getAudioUnitClient() != nullptr)
    {
        instance->releaseResources();
        instance->prepareToPlay (preparedRate, preparedBlock);
    }
}

void HostedInstance::startOver()
{
    startOverPending = false;

    if (instance == nullptr || fresh.exchange (true))
        return;

    instance->reset();

    const auto blockSize = scratch.getNumSamples();

    if (blockSize == 0 || (getNumInputs() == 0 && getNumOutputs() == 0))
        return;

    juce::MidiBuffer none;
    const auto blocks = (int) (20.0 / (blockSize / preparedRate)) + 1;

    for (int b = 0; b < blocks; ++b)
    {
        scratch.clear();
        instance->processBlock (scratch, none);

        if (almostSilent (scratch.getReadPointer (0), blockSize))
            break;
    }
}

double HostedInstance::getTailSeconds() const
{
    return instance != nullptr ? instance->getTailLengthSeconds() : 0.0;
}

int HostedInstance::getNumInputs() const   { return instance != nullptr ? instance->getTotalNumInputChannels() : 0; }
int HostedInstance::getNumOutputs() const  { return instance != nullptr ? instance->getTotalNumOutputChannels() : 0; }

void HostedInstance::setTimeDescriber (DescribeTime describe, const void* owner)
{
    if (playHead != nullptr)
        playHead->setDescriber (std::move (describe), owner);
}

void HostedInstance::clearTimeDescriber (const void* owner)
{
    if (playHead != nullptr)
        playHead->clearDescriber (owner);
}

//==============================================================================
void HostedInstance::prepareMidi (const Block& block)
{
    if (panicNeeded.exchange (false))
    {
        // Each in its own words, as a plugin may heed only some: the keys
        // known to be down, then CC 64, 66, 123, 120 and the bend. CC 121
        // is left out: some plugins take it for their own knobs.
        for (int channel = 1; channel <= 16; ++channel)
        {
            auto& notes = activeNotes[(size_t) channel - 1];

            for (int note = 0; note < 128; ++note)
                if (notes[(size_t) note])
                    midi.addEvent (juce::MidiMessage::noteOff (channel, note), 0);

            notes.reset();
            midi.addEvent (juce::MidiMessage::controllerEvent (channel, 64, 0), 0);
            midi.addEvent (juce::MidiMessage::controllerEvent (channel, 66, 0), 0);
            midi.addEvent (juce::MidiMessage::allNotesOff (channel), 0);
            midi.addEvent (juce::MidiMessage::allSoundOff (channel), 0);
            midi.addEvent (juce::MidiMessage::pitchWheel (channel, 0x2000), 0);
        }

        // As after an all-notes-off below: a reset may have forgotten it.
        if (supportsMpe && ! block.allNotesOff)
            for (const auto event : mpeLayout)
                midi.addEvent (event.getMessage(), 0);
    }

    if (block.allNotesOff)
    {
        for (int channel = 1; channel <= 16; ++channel)
        {
            auto& notes = activeNotes[(size_t) channel - 1];

            if (notes.none())
                continue;

            for (int note = 0; note < 128; ++note)
                if (notes[(size_t) note])
                    midi.addEvent (juce::MidiMessage::noteOff (channel, note), 0);

            // The pedals too, or a held sustain keeps them ringing. An MPE
            // plugin's are reset the way MPE says, on its zone's channels.
            if (! supportsMpe)
            {
                midi.addEvent (juce::MidiMessage::controllerEvent (channel, 66, 0), 0);
                midi.addEvent (juce::MidiMessage::controllerEvent (channel, 64, 0), 0);
            }
            else
            {
                midi.addEvent (juce::MidiMessage::allControllersOff (1), 0);
                midi.addEvent (juce::MidiMessage::allControllersOff (16), 0);
            }

            // Not while playing: some plugins then ignore the note-ons that
            // follow, which is what a jump of the play head is made of.
            if (! block.playing)
                midi.addEvent (juce::MidiMessage::allNotesOff (channel), 0);

            notes.reset();
        }

        // An MPE plugin is told the layout again, as tracktion's host told
        // it: one lower zone over all fifteen member channels. Some (Pianoteq)
        // play differently in MPE mode, and songs made with tracktion's host
        // were heard that way.
        if (supportsMpe)
            for (const auto event : mpeLayout)
                midi.addEvent (event.getMessage(), 0);
    }

    for (size_t m = 0; m < block.numMidi; ++m)
    {
        const auto& message = *block.midi[m];
        const auto channel = (size_t) juce::jlimit (1, 16, message.getChannel()) - 1;

        if (message.isNoteOn())
        {
            auto& notes = activeNotes[channel];

            if (notes[(size_t) message.getNoteNumber()])
                continue;

            notes.set ((size_t) message.getNoteNumber());
        }
        else if (message.isNoteOff())
        {
            activeNotes[channel].reset ((size_t) message.getNoteNumber());
        }

        const auto position = juce::jlimit (0, block.numSamples - 1, juce::roundToInt (message.getTimeStamp() * format.sampleRate));
        midi.addEvent (message, position);
    }
}

void HostedInstance::run (juce::AudioBuffer<float>& buffer)
{
    // Third-party code: whatever it does on this thread is its own business,
    // and RealtimeSanitizer would only report the plugin.
    CARVE_NON_REALTIME_SCOPE;
    instance->processBlock (buffer, midi);
}

void HostedInstance::process (const Block& block)
{
    if (instance == nullptr)
        return;

    fresh = false;

    const auto numSamples = block.numSamples;

    playHead->setBlock (block.timeSeconds, block.playing);
    midi.clear();
    prepareMidi (block);

    if (block.audio != nullptr)
    {
        auto& dest = *block.audio;
        const auto destChannels = dest.getNumChannels();

        if (destChannels <= 0)
            return;

        const auto inputs = getNumInputs();
        const auto channels = scratch.getNumChannels();

        if (destChannels == channels)
        {
            juce::AudioBuffer<float> view (dest.getArrayOfWritePointers(), destChannels, block.startSample, numSamples);
            run (view);
        }
        else
        {
            juce::AudioBuffer<float> work (scratch.getArrayOfWritePointers(), channels, numSamples);

            for (int c = 0; c < channels; ++c)
            {
                if (c < destChannels)
                    work.copyFrom (c, 0, dest, c, block.startSample, numSamples);
                else
                    work.clear (c, 0, numSamples);
            }

            // A mono signal into a stereo plugin goes to both sides; a
            // stereo one into a mono plugin is their average.
            if (destChannels == 1 && inputs == 2)
            {
                work.copyFrom (1, 0, work, 0, 0, numSamples);
            }
            else if (destChannels == 2 && inputs == 1)
            {
                work.addFrom (0, 0, dest, 1, block.startSample, numSamples);
                work.applyGain (0, 0, numSamples, 0.5f);
            }

            run (work);

            for (int c = 0; c < destChannels; ++c)
            {
                if (c < channels)
                    dest.copyFrom (c, block.startSample, work, c, 0, numSamples);
                else if (c < 2)
                    dest.copyFrom (c, block.startSample, work, 0, 0, numSamples);   // mono out to both sides
                else
                    dest.clear (c, block.startSample, numSamples);
            }
        }
    }
    else
    {
        juce::AudioBuffer<float> work (scratch.getArrayOfWritePointers(), scratch.getNumChannels(), numSamples);
        work.clear();
        run (work);
    }
}

//==============================================================================
void HostedInstance::audioProcessorParameterChanged (juce::AudioProcessor*, int, float)
{
    parametersChanged = true;
    triggerAsyncUpdate();
}

void HostedInstance::audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details)
{
    if (details.latencyChanged)
        latencyChanged = true;

    // A program or a preset loaded inside the plugin moves its parameters
    // without telling each one.
    parametersChanged = true;
    processorChanged = true;
    triggerAsyncUpdate();
}

void HostedInstance::handleAsyncUpdate()
{
    if (parametersChanged.exchange (false) && onParametersChanged)
        onParametersChanged();

    if (! processorChanged.exchange (false))
        return;

    // Whoever plays it compensates for a latency it read when it was set up:
    // a new one (a limiter's look-ahead switched on) means setting up again.
    if (latencyChanged.exchange (false) && prepared)
    {
        const auto latency = instance->getLatencySamples() / preparedRate;

        if (! juce::exactlyEqual (latency, latencySeconds.load()))
        {
            latencySeconds = latency;

            if (onLatencyChanged)
                onLatencyChanged();
        }
    }

    if (onChanged)
        onChanged();
}

} // namespace carve::plugins
