#include "HostedPlugin.h"
#include "LiveShared.h"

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
// editor, a preset) comes back through HostedInstance::onParametersChanged.
class HostedPlugin::Parameter : public te::AutomatableParameter
{
public:
    Parameter (const HostedInstance::Parameter& p, HostedPlugin& owner)
        : te::AutomatableParameter (p.id, p.name, owner, { 0.0f, 1.0f }),
          parameter (*p.parameter)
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
juce::ValueTree HostedPlugin::create (const juce::PluginDescription& description)
{
    juce::ValueTree state (te::IDs::PLUGIN);
    state.setProperty (te::IDs::type, xmlTypeName, nullptr);

    if (auto xml = description.createXml())
        state.setProperty (descriptionProperty, xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader()), nullptr);

    return state;
}

HostedPlugin::HostedPlugin (te::PluginCreationInfo creation)
    : te::Plugin (creation)
{
    // The instance the sync keeps for the plugin's model id, if it is making
    // this one and has one of the same plugin: it plays on as it was, a
    // state newer than this tree's included. Otherwise a new one, kept for
    // that id from now on.
    const auto description = readDescription (state);
    const auto key = LiveShared::ScopedCreation::creatingFor();
    if (key.isNotEmpty())
        if (auto kept = LiveShared::findObject<HostedInstance> (key);
            kept != nullptr && kept->getDescription().createIdentifierString() == description.createIdentifierString())
            hosted = std::move (kept);

    madeInstance = hosted == nullptr;
    if (madeInstance)
    {
        const auto rate = edit.engine.getDeviceManager().getSampleRate();
        const auto block = edit.engine.getDeviceManager().getBlockSize();
        hosted = std::make_shared<HostedInstance> (description, rate, block);
        if (key.isNotEmpty())
            LiveShared::addObject (key, hosted);
    }

    if (! hosted->isLoaded())
        return;

    if (madeInstance)
        hosted->restoreState (state[te::IDs::state].toString());

    for (const auto& p : hosted->getParameters())
    {
        auto* parameter = new Parameter (p, *this);
        addAutomatableParameter (*parameter);
        hostedParameters.add (parameter);
    }

    // Not every plugin says its parameters moved, and the ones tracktion
    // holds must not keep the values from before: anything that writes them
    // back (a render's first block) would undo the state.
    hosted->onParametersChanged = [this]
    {
        for (auto* parameter : hostedParameters)
            parameter->refreshFromPlugin();
    };

    // The graph compensates for a latency it read when it was built: a new
    // one (a limiter's look-ahead switched on) means building it again.
    hosted->onLatencyChanged = [this] { edit.restartPlayback(); };
    hosted->onChanged = [this] { changed(); };
    hosted->callbacksOwner = this;
}

HostedPlugin::~HostedPlugin()
{
    notifyListenersOfDeletion();

    // carve-core may play the instance on after this goes, and a shell
    // made in this one's place may have taken the callbacks over.
    if (hosted->callbacksOwner == this)
    {
        hosted->onParametersChanged = nullptr;
        hosted->onLatencyChanged = nullptr;
        hosted->onChanged = nullptr;
        hosted->callbacksOwner = nullptr;
    }
    hosted->clearTimeDescriber (this);

    if (std::exchange (holding, false))
        hosted->removeUser();

    // Parameters hold the plugin's parameters by reference.
    clearParameterList();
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
    // tracktion calls this for its first initialisation and for each new rate
    // or block size; it is one user of the instance however often it calls.
    hosted->addUser ({ info.sampleRate, info.blockSizeSamples, edit.isRendering() });

    if (std::exchange (holding, true))
        hosted->removeUser();

    midiPointers.reserve (4096);

    hosted->setTimeDescriber ([&tempo = edit.tempoSequence] (double seconds, juce::AudioPlayHead::PositionInfo& info)
    {
        auto position = te::createPosition (tempo);
        position.set (te::TimePosition::fromSeconds (seconds));
        const auto signature = position.getTimeSignature();
        info.setBpm (position.getTempo());
        info.setTimeSignature (juce::AudioPlayHead::TimeSignature { signature.numerator, signature.denominator });
        info.setPpqPositionOfLastBarStart (position.getPPQTimeOfBarStart());
        info.setPpqPosition (std::max (position.getPPQTimeOfBarStart(), position.getPPQTime()));
    }, this);
}

void HostedPlugin::deinitialise()
{
    if (std::exchange (holding, false))
        hosted->removeUser();
}

void HostedPlugin::reset()
{
    hosted->reset();
}

void HostedPlugin::startOver()
{
    if (! isEnabled())
    {
        hosted->takeStartOverPending();
        return;
    }

    hosted->startOver();
}

int HostedPlugin::getNumOutputChannelsGivenInputs (int)
{
    return juce::jmax (1, getNumOutputs());
}

void HostedPlugin::getChannelNames (juce::StringArray* ins, juce::StringArray* outs)
{
    auto* instance = hosted->getPlugin();

    if (instance == nullptr)
        return;

    auto addNames = [this, instance] (juce::StringArray& names, bool isInput)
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
void HostedPlugin::applyToBuffer (const te::PluginRenderContext& context)
{
    CARVE_REALTIME_SCOPE;

    if (! hosted->isLoaded() || ! isEnabled())
        return;

    if (hosted->takeStartOverPending())
    {
        // Only in a render, which runs on a thread of its own and need not
        // keep time.
        CARVE_NON_REALTIME_SCOPE;
        hosted->startOver();
    }

    HostedInstance::Block block;
    block.audio = context.destBuffer;
    block.startSample = context.bufferStartSample;
    block.numSamples = context.bufferNumSamples;
    block.playing = context.isPlaying;
    block.timeSeconds = context.editTime.getStart().inSeconds();

    midiPointers.clear();

    if (auto* in = context.bufferForMidiMessages)
    {
        for (const auto& message : *in)
            if (midiPointers.size() < midiPointers.capacity())
                midiPointers.push_back (&message);

        block.allNotesOff = in->isAllNotesOff;
    }

    block.midi = midiPointers.data();
    block.numMidi = midiPointers.size();
    hosted->process (block);

    // What the plugin sends on is what the next one in the chain gets.
    if (context.bufferForMidiMessages != nullptr)
    {
        auto& out = *context.bufferForMidiMessages;
        out.clear();
        const auto rate = hosted->getFormat().sampleRate;

        for (const auto event : hosted->getMidiOut())
            out.addMidiMessage (juce::MidiMessage (event.data, event.numBytes,
                                                   context.midiBufferOffset + event.samplePosition / rate),
                                midiSourceID);
    }
}

} // namespace carve::plugins
