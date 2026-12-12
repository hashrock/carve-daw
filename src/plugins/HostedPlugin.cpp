#include "HostedPlugin.h"

#include <algorithm>
#include <map>
#include <utility>

#include "base/RealtimeScope.h"

namespace carve::plugins
{

namespace
{
    const juce::Identifier descriptionProperty ("description");

    juce::PluginDescription readDescription (const juce::ValueTree& state)
    {
        juce::PluginDescription description;

        if (auto xml = juce::parseXML (state[descriptionProperty].toString()))
            description.loadFromXml (*xml);

        return description;
    }
} // namespace

//==============================================================================
// One of the plugin's own parameters, as tracktion automates it. The value
// goes to the plugin as it changes; what the plugin changes itself (its own
// editor, a preset) comes back through HostedPlugin's listener.
class HostedPlugin::Parameter : public te::AutomatableParameter
{
public:
    Parameter (const juce::String& id, const juce::String& name, HostedPlugin& owner,
               juce::AudioProcessorParameter& parameterToUse)
        : te::AutomatableParameter (id, name, owner, { 0.0f, 1.0f }),
          parameter (parameterToUse)
    {
        setParameter (parameter.getValue(), juce::dontSendNotification);
    }

    ~Parameter() override  { notifyListenersOfDeletion(); }

    void refreshFromPlugin()
    {
        // A lane drives it: the curve is what it is, not the plugin.
        if (! isAutomationActive())
            setParameter (parameter.getValue(), juce::dontSendNotification);
    }

    std::optional<float> getDefaultValue() const override   { return parameter.getDefaultValue(); }
    juce::String valueToString (float value) override       { return parameter.getText (value, 32); }
    float stringToValue (const juce::String& s) override    { return parameter.getValueForText (s); }
    juce::String getCurrentValueAsString() override         { return parameter.getCurrentValueAsText(); }
    juce::String getLabel() override                        { return parameter.getLabel(); }
    bool isDiscrete() const override                        { return parameter.isDiscrete(); }

    void parameterChanged (float value, bool) override
    {
        if (! juce::exactlyEqual (parameter.getValue(), value))
            parameter.setValue (value);
    }

private:
    juce::AudioProcessorParameter& parameter;
};

//==============================================================================
// Where the song is, for a plugin that follows the tempo (a delay in note
// values, an arpeggiator). Kept from the last block rather than read from
// its context, as some plugins ask from the message thread.
class HostedPlugin::PlayHead : public juce::AudioPlayHead
{
public:
    explicit PlayHead (te::Edit& e) : edit (e) {}

    void setContext (const te::PluginRenderContext& context)
    {
        time = context.editTime.getStart().inSeconds();
        playing = context.isPlaying;
    }

    juce::Optional<PositionInfo> getPosition() const override
    {
        const auto seconds = time.load();
        auto position = te::createPosition (edit.tempoSequence);
        position.set (te::TimePosition::fromSeconds (seconds));

        PositionInfo info;
        const auto signature = position.getTimeSignature();
        info.setBpm (position.getTempo());
        info.setTimeSignature (juce::AudioPlayHead::TimeSignature { signature.numerator, signature.denominator });
        info.setTimeInSeconds (seconds);
        info.setTimeInSamples ((juce::int64) std::llround (seconds * sampleRate.load()));
        info.setPpqPositionOfLastBarStart (position.getPPQTimeOfBarStart());
        info.setPpqPosition (std::max (position.getPPQTimeOfBarStart(), position.getPPQTime()));
        info.setIsPlaying (playing.load());
        return info;
    }

    std::atomic<double> sampleRate { 44100.0 };

private:
    te::Edit& edit;
    std::atomic<double> time { 0.0 };
    std::atomic<bool> playing { false };
};

//==============================================================================
juce::ValueTree HostedPlugin::create (const juce::PluginDescription& description)
{
    juce::ValueTree state (te::IDs::PLUGIN);
    state.setProperty (te::IDs::type, xmlTypeName, nullptr);

    if (auto xml = description.createXml())
        state.setProperty (descriptionProperty, xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()), nullptr);

    return state;
}

HostedPlugin::HostedPlugin (te::PluginCreationInfo creation)
    : te::Plugin (creation),
      description (readDescription (state))
{
    const auto rate = edit.engine.getDeviceManager().getSampleRate();
    const auto block = edit.engine.getDeviceManager().getBlockSize();

    juce::String error;
    instance = host->createInstance (description, rate > 0 ? rate : 44100.0, block > 0 ? block : 512, error);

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

    playHead = std::make_unique<PlayHead> (edit);
    restoreState (state[te::IDs::state].toString());
    buildParameters();
    instance->addListener (this);
}

HostedPlugin::~HostedPlugin()
{
    notifyListenersOfDeletion();
    cancelPendingUpdate();

    if (instance != nullptr)
    {
        instance->removeListener (this);
        instance->setPlayHead (nullptr);
    }

    // Parameters hold the plugin's parameters by reference: gone first.
    clearParameterList();
    instance.reset();
}

void HostedPlugin::buildParameters()
{
    // The ids ExternalPlugin gave them, so automation saved with it plays:
    // the parameter's own id where it has one, its index where not, and only
    // the automatable ones. A name used twice gets a number.
    std::map<juce::String, int> namesUsed;
    const auto& parameters = instance->getParameters();

    for (int i = 0; i < parameters.size(); ++i)
    {
        auto* parameter = parameters.getUnchecked (i);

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

        auto* hosted = new Parameter (id, name, *this, *parameter);
        addAutomatableParameter (*hosted);
        hostedParameters.add (hosted);
    }
}

//==============================================================================
juce::String HostedPlugin::saveState() const
{
    if (instance == nullptr)
        return {};

    juce::MemoryBlock block;
    instance->getStateInformation (block);
    return block.isEmpty() ? juce::String() : block.toBase64Encoding();
}

void HostedPlugin::restoreState (const juce::String& base64)
{
    if (instance == nullptr || base64.isEmpty())
        return;

    juce::MemoryBlock block;

    if (! block.fromBase64Encoding (base64) || block.isEmpty())
        return;

    instance->setStateInformation (block.getData(), (int) block.getSize());

    // Not every plugin says its parameters moved, and the ones tracktion
    // holds must not keep the values from before: anything that writes them
    // back (a render's first block) would undo the state.
    for (auto* parameter : hostedParameters)
        parameter->refreshFromPlugin();
}

void HostedPlugin::flushPluginStateToValueTree()
{
    te::Plugin::flushPluginStateToValueTree();

    if (const auto chunk = saveState(); chunk.isNotEmpty())
        state.setProperty (te::IDs::state, chunk, getUndoManager());
}

//==============================================================================
void HostedPlugin::initialise (const te::PluginInitialisationInfo& info)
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
    renderingOffline = edit.isRendering();
    instance->setNonRealtime (renderingOffline);

    // Prepared again only when the rate or block size changes: VST3 plugins
    // close their MIDI input on releaseResources and some never open it
    // again, so a synth would go silent.
    if (! prepared || ! juce::exactlyEqual (info.sampleRate, preparedRate) || info.blockSizeSamples != preparedBlock)
    {
        instance->prepareToPlay (info.sampleRate, info.blockSizeSamples);
        prepared = true;
        preparedRate = info.sampleRate;
        preparedBlock = info.blockSizeSamples;
    }

    latencySeconds = instance->getLatencySamples() / info.sampleRate;

    // Spelled out rather than jmax (1, ...): clang-tidy's analyser does not
    // see through jmax and takes the buffer below for one of no channels.
    const auto channels = std::max (getNumInputs(), getNumOutputs());
    scratch.setSize (channels > 0 ? channels : 1, info.blockSizeSamples);
    midi.ensureSize (4096);

    playHead->sampleRate = info.sampleRate;
    instance->setPlayHead (playHead.get());

    // Not here but before the first block: a plugin flushed straight after
    // prepareToPlay can come out of it otherwise than one flushed a moment
    // later (Pianoteq does), and tracktion's renderer flushed only once the
    // whole graph was prepared.
    startOverPending = renderingOffline;
}

void HostedPlugin::startOver()
{
    // Not twice in a row: some plugins (Pianoteq) are not quite the same
    // after a reset, their output depending on all they have played since
    // they were loaded, so a second flush would make a render differ from
    // the one before for no reason.
    startOverPending = false;

    if (instance == nullptr || ! isEnabled() || fresh.exchange (true))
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

        if (te::isAudioDataAlmostSilent (scratch.getReadPointer (0), blockSize))
            break;
    }
}

void HostedPlugin::deinitialise()
{
    if (instance == nullptr)
        return;

    instance->setPlayHead (nullptr);

    if (std::exchange (renderingOffline, false))
        instance->setNonRealtime (false);
}

void HostedPlugin::reset()
{
    if (instance != nullptr)
        instance->reset();

    fresh = false;   // reset alone is not what startOver does
}

void HostedPlugin::midiPanic()
{
    panicNeeded = true;
}

double HostedPlugin::getTailLength() const
{
    return instance != nullptr ? instance->getTailLengthSeconds() : 0.0;
}

int HostedPlugin::getNumInputs() const   { return instance != nullptr ? instance->getTotalNumInputChannels() : 0; }
int HostedPlugin::getNumOutputs() const  { return instance != nullptr ? instance->getTotalNumOutputChannels() : 0; }

int HostedPlugin::getNumOutputChannelsGivenInputs (int)
{
    return juce::jmax (1, getNumOutputs());
}

void HostedPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
{
    if (instance == nullptr)
        return;

    auto addNames = [this] (juce::StringArray& names, bool isInput)
    {
        auto* bus = instance->getBus (isInput, 0);
        const auto count = isInput ? getNumInputs() : getNumOutputs();

        for (int i = 0; i < count; ++i)
        {
            auto name = bus != nullptr ? juce::AudioChannelSet::getChannelTypeName (bus->getCurrentLayout().getTypeOfChannel (i))
                                       : juce::String();
            names.add (name.isNotEmpty() ? name : TRANS ("Unnamed"));
        }
    };

    if (ins != nullptr)
        addNames (*ins, true);

    if (outs != nullptr)
        addNames (*outs, false);
}

//==============================================================================
void HostedPlugin::prepareMidi (te::MidiMessageArray& incoming, int numSamples, bool isPlaying)
{
    if (panicNeeded.exchange (false))
    {
        for (int channel = 1; channel <= 16; ++channel)
        {
            midi.addEvent (juce::MidiMessage::allNotesOff (channel), 0);
            midi.addEvent (juce::MidiMessage::controllerEvent (channel, 64, 0), 0);
        }
    }

    if (incoming.isAllNotesOff)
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
            if (! isPlaying)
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

    for (auto& message : incoming)
    {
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

        const auto position = juce::jlimit (0, numSamples - 1, juce::roundToInt (message.getTimeStamp() * sampleRate));
        midi.addEvent (message, position);
    }
}

void HostedPlugin::process (juce::AudioBuffer<float>& buffer)
{
    // Third-party code: whatever it does on this thread is its own business,
    // and RealtimeSanitizer would only report the plugin.
    CARVE_NON_REALTIME_SCOPE;
    instance->processBlock (buffer, midi);
}

void HostedPlugin::applyToBuffer (const te::PluginRenderContext& context)
{
    CARVE_REALTIME_SCOPE;

    if (instance == nullptr || ! isEnabled())
        return;

    if (startOverPending)
    {
        // Only in a render, which runs on a thread of its own and need not
        // keep time.
        CARVE_NON_REALTIME_SCOPE;
        startOver();
    }

    fresh = false;

    const auto numSamples = context.bufferNumSamples;

    playHead->setContext (context);
    midi.clear();

    if (context.bufferForMidiMessages != nullptr)
        prepareMidi (*context.bufferForMidiMessages, numSamples, context.isPlaying);

    if (context.destBuffer != nullptr)
    {
        auto& dest = *context.destBuffer;
        const auto destChannels = dest.getNumChannels();

        if (destChannels <= 0)
            return;

        const auto inputs = getNumInputs();
        const auto channels = scratch.getNumChannels();

        if (destChannels == channels)
        {
            juce::AudioBuffer<float> view (dest.getArrayOfWritePointers(), destChannels,
                                           context.bufferStartSample, numSamples);
            process (view);
        }
        else
        {
            juce::AudioBuffer<float> work (scratch.getArrayOfWritePointers(), channels, numSamples);

            for (int c = 0; c < channels; ++c)
            {
                if (c < destChannels)
                    work.copyFrom (c, 0, dest, c, context.bufferStartSample, numSamples);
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
                work.addFrom (0, 0, dest, 1, context.bufferStartSample, numSamples);
                work.applyGain (0, 0, numSamples, 0.5f);
            }

            process (work);

            for (int c = 0; c < destChannels; ++c)
            {
                if (c < channels)
                    dest.copyFrom (c, context.bufferStartSample, work, c, 0, numSamples);
                else if (c < 2)
                    dest.copyFrom (c, context.bufferStartSample, work, 0, 0, numSamples);   // mono out to both sides
                else
                    dest.clear (c, context.bufferStartSample, numSamples);
            }
        }
    }
    else
    {
        juce::AudioBuffer<float> work (scratch.getArrayOfWritePointers(), scratch.getNumChannels(), numSamples);
        work.clear();
        process (work);
    }

    // What the plugin sends on is what the next one in the chain gets.
    if (context.bufferForMidiMessages != nullptr)
    {
        auto& out = *context.bufferForMidiMessages;
        out.clear();

        for (const auto event : midi)
            out.addMidiMessage (juce::MidiMessage (event.data, event.numBytes,
                                                   context.midiBufferOffset + event.samplePosition / sampleRate),
                                midiSourceID);
    }
}

//==============================================================================
void HostedPlugin::audioProcessorParameterChanged (juce::AudioProcessor*, int, float)
{
    parametersChanged = true;
    triggerAsyncUpdate();
}

void HostedPlugin::audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details)
{
    if (details.latencyChanged)
        latencyChanged = true;

    // A program or a preset loaded inside the plugin moves its parameters
    // without telling each one.
    parametersChanged = true;
    processorChanged = true;
    triggerAsyncUpdate();
}

void HostedPlugin::handleAsyncUpdate()
{
    if (parametersChanged.exchange (false))
        for (auto* parameter : hostedParameters)
            parameter->refreshFromPlugin();

    if (! processorChanged.exchange (false))
        return;

    // The graph compensates for a latency it read when it was built: a new
    // one (a limiter's look-ahead switched on) means building it again.
    if (latencyChanged.exchange (false) && prepared)
    {
        const auto latency = instance->getLatencySamples() / preparedRate;

        if (! juce::exactlyEqual (latency, latencySeconds.load()))
        {
            latencySeconds = latency;
            edit.restartPlayback();
        }
    }

    changed();
}

} // namespace carve::plugins
