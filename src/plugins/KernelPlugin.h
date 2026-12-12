#pragma once

#include <array>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "base/RealtimeScope.h"
#include "kernels/plugin/PluginKernel.h"
#include "kernels/plugin/RustPort.h"
#include "LiveShared.h"
#include "Parameter.h"

namespace te = tracktion;

namespace carve::plugins
{

// Shows a plugin of Carve's own type (kernels/plugin/PluginKernel.h) to
// tracktion as a te::Plugin, so it plays in both engines while songs move
// from one to the other.
//
// It keeps what tracktion needs and the kernel must not see: each parameter's
// CachedValue (the PLUGIN element's property, so a song's state keeps its
// shape) and its AutomatableParameter, read once a block and handed to the
// kernel as plain floats. initialise() and reset() both make the kernel new
// (kernels::Instance), so "reset as a new instance" holds for every plugin
// on this type without one of them writing a reset().
//
// A plugin whose window or sync needs more than the parameters (a meter, a
// named parameter, what the message thread hands it) derives from this and
// adds that, reading the kernel's Shared; a plain one is just an alias.
//
// A kernel may also transpose the MIDI passing through it, as the pitch
// shifter does: static int midiTranspose (std::span<const float> parameters).
template <kernels::PluginKernel K>
class KernelPlugin : public te::Plugin,
                     public ModelBound
{
public:
    // The kernel's description: its parameter enums and helpers. For a port
    // (kernels::Ported) that is the C++ kernel it was made from.
    using Kernel = kernels::DescriptionOf<K>;

    static constexpr const char* xmlTypeName = K::info.xmlTypeName;
    static constexpr size_t numParameters = kernels::numParameters<K>;

    static const char* getPluginName()  { return K::info.name; }

    explicit KernelPlugin (te::PluginCreationInfo creation) : te::Plugin (creation)
    {
        auto um = getUndoManager();

        for (size_t i = 0; i < numParameters; ++i)
            values[i].referTo (state, juce::Identifier (K::parameters[i].property), um, K::parameters[i].defaultValue);

        for (size_t i = 0; i < numParameters; ++i)
        {
            const auto& p = K::parameters[i];
            parameters[i] = addParam (p.id, TRANS (p.name), { p.start, p.end, p.interval, p.skew }, p.toText, p.fromText);
        }

        for (size_t i = 0; i < numParameters; ++i)
            parameters[i]->attachToCurrentValue (values[i]);

        // What everything outside this shell edits (Parameter.h), reading
        // the live value tracktion's automation gives the parameter.
        for (size_t i = 0; i < numParameters; ++i)
        {
            modelParameters[i] = std::make_shared<Parameter> (K::parameters[i], state);
            modelParameters[i]->setLiveValue ([p = parameters[i]] { return p->getCurrentValue(); });
            modelParameters[i]->setOnOwnWrite ([p = parameters[i]] { p->updateFromAttachedValue(); });
        }

        if constexpr (K::info.takesMidi)
            midiScratch.reserve (maxMidiPerBlock);

    }

    ~KernelPlugin() override
    {
        notifyListenersOfDeletion();

        for (auto& parameter : parameters)
            parameter->detachFromCurrentValue();
    }

    juce::String getName() const override             { return K::info.name; }
    juce::String getPluginType() override             { return xmlTypeName; }
    juce::String getShortName (int) override          { return K::info.shortName; }
    juce::String getSelectableDescription() override  { return TRANS (K::info.name); }

    int getNumOutputChannelsGivenInputs (int numInputChannels) override
    {
        return juce::jmin (numInputChannels, K::info.maxOutputChannels);
    }

    bool takesMidiInput() override                 { return K::info.takesMidi; }
    bool isSynth() override                        { return K::info.instrument; }
    bool producesAudioWhenNoAudioInput() override  { return K::info.instrument || isAutomationNeeded(); }

    double getLatencySeconds() override
    {
        return kernel.getLatencySamples() / kernel.getSpec().sampleRate;
    }

    double getTailLength() const override  { return kernel.getTailSeconds(); }

    void initialise (const te::PluginInitialisationInfo& info) override
    {
        kernel.prepare ({ info.sampleRate, info.blockSizeSamples, {} }, currentValues());
    }

    void deinitialise() override {}

    void reset() override  { kernel.reset (currentValues()); }

    void applyToBuffer (const te::PluginRenderContext& fc) override
    {
        CARVE_REALTIME_SCOPE;

        if (fc.destBuffer == nullptr)
            return;

        SCOPED_REALTIME_CHECK

        const auto current = currentValues();

        std::array<float*, maxChannels> channels {};
        const auto numChannels = juce::jmin (maxChannels, fc.destBuffer->getNumChannels());
        for (int channel = 0; channel < numChannels; ++channel)
            channels[(size_t) channel] = fc.destBuffer->getWritePointer (channel, fc.bufferStartSample);

        kernels::ProcessBlock block;
        block.channels = channels.data();
        block.numChannels = numChannels;
        block.numSamples = fc.bufferNumSamples;
        block.parameters = current;
        block.time = fc.editTime.getStart().inSeconds();
        block.playing = fc.isPlaying;
        block.rendering = fc.isRendering;

        if constexpr (K::info.readsTempo)
        {
            tempoPosition.set (fc.editTime.getStart());
            block.bpm = juce::jmax (1.0, tempoPosition.getTempo());
        }

        if constexpr (K::info.takesMidi)
        {
            // Pointers, within the capacity reserved up front, so nothing
            // allocates (copying a SysEx would). A block with more than that
            // many events loses the rest.
            midiScratch.clear();
            if (fc.bufferForMidiMessages != nullptr)
            {
                block.allNotesOff = fc.bufferForMidiMessages->isAllNotesOff;
                for (const auto& message : *fc.bufferForMidiMessages)
                    if (midiScratch.size() < maxMidiPerBlock)
                        midiScratch.push_back (&message);
            }
            block.midi = { midiScratch.data(), midiScratch.size() };
        }

        kernel.process (block);

        if constexpr (requires { { K::midiTranspose (block.parameters) } -> std::convertible_to<int>; })
            if (fc.bufferForMidiMessages != nullptr)
                fc.bufferForMidiMessages->addToNoteNumbers (K::midiTranspose (block.parameters));
    }

    void restorePluginStateFromValueTree (const juce::ValueTree& v) override
    {
        // As te::copyPropertiesToCachedValues: a property the tree lacks goes
        // back to its default.
        for (auto& value : values)
        {
            if (auto* property = v.getPropertyPointer (value.getPropertyID()))
                value = static_cast<float> (*property);
            else
                value.resetToDefault();
        }

        for (auto parameter : getAutomatableParameters())
            parameter->updateFromAttachedValue();
    }

    // Each parameter, in the order of K::parameters, as windows and presets
    // edit it: through the song model once the sync has bound this plugin.
    Parameter& getParameter (size_t index) override  { return *modelParameters[index]; }
    ParameterPtr getParameterPtr (size_t index) const  { return modelParameters[index]; }
    size_t getNumParameters() const override  { return numParameters; }

    // ModelBound: the sync points the parameters at the model's PLUGIN tree,
    // and makes this plugin's Shared the one its model id shares (LiveShared):
    // already so for a shell the sync made, under its ScopedCreation.
    void bindModelState (juce::ValueTree modelState, juce::UndoManager* um, const juce::String& modelKey) override
    {
        modelTree = modelState;
        modelUndo = modelState.isValid() ? um : nullptr;
        for (auto& parameter : modelParameters)
            parameter->bindTo (modelState, um);

        if constexpr (kernels::hasShared<K>)
            if (modelKey.isNotEmpty() && LiveShared::find<K> (modelKey) != sharedOwner)
                LiveShared::add<K> (modelKey, sharedOwner);
    }

    juce::ValueTree getEditState() const override  { return modelTree.isValid() ? modelTree : state; }
    juce::UndoManager* getEditUndoManager() const override  { return modelUndo; }

    // What the kernel shares with the window and the sync (K::Shared).
    typename kernels::Instance<K>::Shared& getShared() noexcept  { return kernel.getShared(); }
    const typename kernels::Instance<K>::Shared& getShared() const noexcept  { return kernel.getShared(); }

protected:
    // Each parameter's value now, in the order of K::parameters.
    std::array<float, numParameters> currentValues() const
    {
        std::array<float, numParameters> current;
        for (size_t i = 0; i < numParameters; ++i)
            current[i] = parameters[i]->getCurrentValue();
        return current;
    }

private:
    static constexpr int maxChannels = 8;
    static constexpr size_t maxMidiPerBlock = 1024;

    std::array<juce::CachedValue<float>, numParameters> values;
    std::array<te::AutomatableParameter::Ptr, numParameters> parameters;
    std::array<ParameterPtr, numParameters> modelParameters;
    juce::ValueTree modelTree;
    juce::UndoManager* modelUndo = nullptr;
    std::vector<const juce::MidiMessage*> midiScratch;
    te::tempo::Sequence::Position tempoPosition { te::createPosition (edit.tempoSequence) };

    // The Shared is held apart from the kernel: the one the sync keeps for
    // the plugin's model id (LiveShared) when the sync is making this shell,
    // so carve-core and the windows reach it with only the song in hand.
    // Before `kernel`, which borrows it.
    static std::shared_ptr<kernels::SharedType<K>> makeShared()
    {
        if constexpr (kernels::hasShared<K>)
        {
            if (const auto key = LiveShared::ScopedCreation::creatingFor(); key.isNotEmpty())
                return LiveShared::obtain<K> (key);
            return std::make_shared<kernels::SharedType<K>>();
        }
        else
            return nullptr;
    }

    kernels::Instance<K> makeKernel()
    {
        if constexpr (kernels::hasShared<K>)
            return kernels::Instance<K> (*sharedOwner);
        else
            return kernels::Instance<K>();
    }

    std::shared_ptr<kernels::SharedType<K>> sharedOwner { makeShared() };
    kernels::Instance<K> kernel { makeKernel() };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KernelPlugin)
};

} // namespace carve::plugins
