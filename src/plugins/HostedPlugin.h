#pragma once

#include <memory>
#include <vector>

#include <tracktion_engine/tracktion_engine.h>

#include "HostedInstance.h"

namespace te = tracktion;

namespace carve::plugins
{

// A third-party VST3 / AU plugin as tracktion sees it: a te::Plugin over the
// HostedInstance that does the hosting (HostedInstance.h), so tracktion's
// graph can play it while tracktion still plays songs. carve-core plays the
// same HostedInstance directly, without this (sync/CoreRender.cpp), and goes
// on with it when a song switches engines. It takes the place of tracktion's
// ExternalPlugin, and goes when tracktion's playback does (M3 stage 3 13).
//
// What is tracktion's here: the plugin's parameters as AutomatableParameters
// (under the ids ExternalPlugin gave them, so a song's automation lanes still
// find them), the counting of tracktion's initialisations as one user of the
// instance, and the PLUGIN element.
//
// The song keeps the plugin's state itself (model::Generator and
// model::Effect hold the description and the base64 chunk; the sync code
// hands it over with restoreState and reads it back with saveState). The
// PLUGIN element carries a copy too, written by flushPluginStateToValueTree
// and read when one is built from it, so a copied Edit loses nothing.
class HostedPlugin : public te::Plugin
{
public:
    static constexpr const char* xmlTypeName = "carveHosted";
    static const char* getPluginName()  { return "External plugin"; }

    // The PLUGIN element of a new one, for PluginCache::createNewPlugin.
    static juce::ValueTree create (const juce::PluginDescription&);

    explicit HostedPlugin (te::PluginCreationInfo);
    ~HostedPlugin() override;

    // The hosting itself, which carve-core plays without this te::Plugin.
    const std::shared_ptr<HostedInstance>& getHosted() const  { return hosted; }

    // The plugin, or null if it did not load (not installed, or a build that
    // hosts no plugins); then it is silent, or passes its input through.
    juce::AudioPluginInstance* getAudioPluginInstance() const  { return hosted->getPlugin(); }

    // The description it was made from: what the song names it by.
    const juce::PluginDescription& getDescription() const  { return hosted->getDescription(); }

    // The plugin's state as the song stores it (base64), and back.
    juce::String saveState() const                 { return hosted->saveState(); }
    void restoreState (const juce::String& base64)  { hosted->restoreState (base64); }

    // Whether this shell made its instance, rather than taking over the one
    // the sync kept for its model id (which holds a state newer than the
    // song's, and is not to be handed the song's again).
    bool madeItsInstance() const  { return madeInstance; }

    // HostedInstance::startOver, if the plugin is on.
    void startOver();

    juce::String getName() const override              { return getDescription().name; }
    juce::String getVendor() override                  { return getDescription().manufacturerName; }
    juce::String getPluginType() override              { return xmlTypeName; }
    juce::String getSelectableDescription() override   { return getDescription().name; }
    juce::String getIdentifierString() override        { return getDescription().createIdentifierString(); }

    void initialise (const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void reset() override;
    void midiPanic() override  { hosted->panic(); }
    void applyToBuffer (const te::PluginRenderContext&) override;
    void flushPluginStateToValueTree() override;

    bool isSynth() override                          { return getDescription().isInstrument; }
    bool takesMidiInput() override                   { return hosted->acceptsMidi(); }
    bool takesAudioInput() override                  { return ! isSynth(); }
    bool producesAudioWhenNoAudioInput() override    { return isAutomationNeeded() || isSynth() || ! noTail(); }
    bool noTail() override                           { return getTailLength() <= 0.0; }
    double getTailLength() const override            { return hosted->getTailSeconds(); }
    double getLatencySeconds() override              { return hosted->getLatencySeconds(); }
    bool isMissing() override                        { return ! hosted->isLoaded(); }
    int getNumOutputChannelsGivenInputs (int) override;
    void getChannelNames (juce::StringArray* ins, juce::StringArray* outs) override;
    juce::AudioProcessor* getWrappedAudioProcessor() const override  { return hosted->getPlugin(); }

    int getNumInputs() const   { return hosted->getNumInputs(); }
    int getNumOutputs() const  { return hosted->getNumOutputs(); }

private:
    class Parameter;

    std::shared_ptr<HostedInstance> hosted;
    bool madeInstance = true;
    juce::Array<Parameter*> hostedParameters;
    bool holding = false;   // tracktion's initialisations count as one user of `hosted`
    std::vector<const juce::MidiMessage*> midiPointers;
    const te::MPESourceID midiSourceID = te::createUniqueMPESourceID();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedPlugin)
};

} // namespace carve::plugins
