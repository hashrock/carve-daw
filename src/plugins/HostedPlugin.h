#pragma once

#include <array>
#include <atomic>
#include <bitset>
#include <memory>

#include <tracktion_engine/tracktion_engine.h>

#include "PluginHost.h"

namespace te = tracktion;

namespace carve::plugins
{

// A third-party VST3 / AU plugin, loaded by JUCE (PluginHost) and shown to
// tracktion as a te::Plugin, so it plays in both engines: tracktion's graph
// calls applyToBuffer, and so does carve-core through sync/CoreRender.cpp.
// It takes the place of tracktion's ExternalPlugin.
//
// Not a KernelPlugin: a kernel is Carve's own DSP, made new on reset, its
// state a list of floats. Here the DSP and the state belong to the plugin --
// a block of bytes only it can read, and an instance that is reset rather
// than made again (loading one can take seconds). What this keeps is the
// part a host has to do: MIDI in and out, channel counts, the play head,
// latency, and the plugin's parameters as AutomatableParameters, under the
// same ids ExternalPlugin gave them, so a song's automation lanes still find
// them.
//
// The song keeps the plugin's state itself (model::Generator and
// model::Effect hold the description and the base64 chunk; the sync code
// hands it over with restoreState and reads it back with saveState). The
// PLUGIN element carries a copy too, written by flushPluginStateToValueTree
// and read when one is built from it, so a copied Edit loses nothing.
class HostedPlugin : public te::Plugin,
                     private juce::AudioProcessorListener,
                     private juce::AsyncUpdater
{
public:
    static constexpr const char* xmlTypeName = "carveHosted";
    static const char* getPluginName()  { return "External plugin"; }

    // The PLUGIN element of a new one, for PluginCache::createNewPlugin.
    static juce::ValueTree create (const juce::PluginDescription&);

    explicit HostedPlugin (te::PluginCreationInfo);
    ~HostedPlugin() override;

    // The plugin, or null if it did not load (not installed, or a build that
    // hosts no plugins); then it is silent, or passes its input through.
    juce::AudioPluginInstance* getAudioPluginInstance() const  { return instance.get(); }

    // The description it was made from: what the song names it by.
    const juce::PluginDescription& getDescription() const  { return description; }

    // The plugin's state as the song stores it (base64), and back. An empty
    // or unreadable one leaves the plugin as it is.
    juce::String saveState() const;
    void restoreState (const juce::String& base64);

    // Starts the plugin over for a render, as tracktion's renderer did for
    // its ExternalPlugin: reset, then fed silence until it gives silence
    // back (twenty seconds at most), so a reverb's tail or a voice left from
    // playback is not in the file. Done before the first block when the Edit
    // is rendering; carve-core's export asks for it itself (sync/CoreRender.cpp).
    // Nothing if it has not played since it last started over. Message
    // thread, or the render's own before its first block.
    void startOver();

    juce::String getName() const override              { return description.name; }
    juce::String getVendor() override                  { return description.manufacturerName; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return description.name; }
    juce::String getIdentifierString() override        { return description.createIdentifierString(); }

    void initialise (const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void reset() override;
    void midiPanic() override;
    void applyToBuffer (const te::PluginRenderContext&) override;
    void flushPluginStateToValueTree() override;

    bool isSynth() override                          { return description.isInstrument; }
    bool takesMidiInput() override                   { return instance != nullptr && instance->acceptsMidi(); }
    bool takesAudioInput() override                  { return ! isSynth(); }
    bool producesAudioWhenNoAudioInput() override    { return isAutomationNeeded() || isSynth() || ! noTail(); }
    bool noTail() override                           { return getTailLength() <= 0.0; }
    double getTailLength() const override;
    double getLatencySeconds() override              { return latencySeconds.load(); }
    bool isMissing() override                        { return instance == nullptr; }
    int getNumOutputChannelsGivenInputs (int) override;
    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override;
    juce::AudioProcessor* getWrappedAudioProcessor() const override  { return instance.get(); }

    int getNumInputs() const;
    int getNumOutputs() const;

private:
    class Parameter;
    class PlayHead;

    void buildParameters();
    void prepareMidi (te::MidiMessageArray&, int numSamples, bool isPlaying);
    void process (juce::AudioBuffer<float>&);

    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override;
    void handleAsyncUpdate() override;

    PluginHost::Ptr host;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    std::unique_ptr<PlayHead> playHead;
    juce::Array<Parameter*> hostedParameters;

    // Made in initialise, for the render: a plugin whose channel count is
    // not the buffer's is processed in this one.
    juce::AudioBuffer<float> scratch;
    juce::MidiBuffer midi;
    bool supportsMpe = false;
    juce::MidiBuffer mpeLayout;

    // Which notes the plugin is holding, per channel, so that an all-notes-
    // off from the graph (a stop, a jump) can be sent as the note-offs a
    // plugin is sure to understand, and a second note-on for a note already
    // down is not sent at all.
    std::array<std::bitset<128>, 16> activeNotes;
    std::atomic<bool> panicNeeded { false }, fresh { false }, startOverPending { false };

    std::atomic<double> latencySeconds { 0.0 };
    bool prepared = false, renderingOffline = false;
    double preparedRate = 0.0;
    int preparedBlock = 0;
    std::atomic<bool> latencyChanged { false }, parametersChanged { false }, processorChanged { false };
    const te::MPESourceID midiSourceID = te::createUniqueMPESourceID();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedPlugin)
};

} // namespace carve::plugins
